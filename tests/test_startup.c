/* SPDX-License-Identifier: BSD-3-Clause
 * Full startup protocol over an inherited local socketpair: authentication,
 * message-bus Hello, production registration, factory CreateEngine, key input,
 * then live connection closure. The host may prohibit new AF_UNIX socket().
 */
#define _GNU_SOURCE
#include "shizc.h"
#include "shizc_startup.h"
#include "shizc_ibus.h"
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wvariadic-macros"
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#endif
#include <ibus.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(x) do {if(!(x)){fprintf(stderr,"startup check line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
static const char daemon_xml[]=
 "<node><interface name='org.freedesktop.DBus'>"
 "<method name='Hello'><arg type='s' direction='out'/></method>"
 "<method name='RequestName'><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='u' direction='out'/></method>"
 "</interface></node>";
static const char ibus_xml[]=
 "<node><interface name='org.freedesktop.IBus'>"
 "<method name='RegisterComponent'><arg type='v' direction='in'/></method>"
 "</interface></node>";
static int fd_pair[2],scenario;
static GDBusConnection *server;
static GMainContext *daemon_context;
static GMainLoop *daemon_loop,*main_loop;
static GVariant *reply;
static GError *reply_error;
static gboolean timeout_fired,closed_received;
static gint hello_calls,request_calls,register_calls;
static unsigned commits;
static char last_commit[SHIZC_MAX_OUTPUT];
static void daemon_method(GDBusConnection *connection,const gchar *sender,
 const gchar *path,const gchar *interface,const gchar *method,GVariant *args,
 GDBusMethodInvocation *invocation,gpointer unused) {
    (void)connection;(void)sender;(void)path;(void)interface;(void)unused;
    if(!strcmp(method,"Hello")) {
        g_atomic_int_inc(&hello_calls);
        g_dbus_method_invocation_return_value(invocation,g_variant_new("(s)",":1.77"));
    } else if(!strcmp(method,"RequestName")) {
        const gchar *name;guint32 flags;g_variant_get(args,"(&su)",&name,&flags);
        CHECK(!strcmp(name,"org.freedesktop.IBus.Shizc"));CHECK(flags==IBUS_BUS_NAME_FLAG_DO_NOT_QUEUE);
        g_atomic_int_inc(&request_calls);
        if(scenario==3)
            g_dbus_method_invocation_return_dbus_error(invocation,"org.freedesktop.DBus.Error.AccessDenied","startup fixture denial");
        else g_dbus_method_invocation_return_value(invocation,g_variant_new("(u)",scenario==2?3u:1u));
    } else if(!strcmp(method,"RegisterComponent")) {
        GVariant *variant;g_variant_get(args,"(v)",&variant);
        IBusSerializable *object=ibus_serializable_deserialize(variant);
        CHECK(object && IBUS_IS_COMPONENT(object));
        CHECK(!strcmp(ibus_component_get_name(IBUS_COMPONENT(object)),"org.freedesktop.IBus.Shizc"));
        GList *engines=ibus_component_get_engines(IBUS_COMPONENT(object));
        CHECK(engines && !engines->next);
        CHECK(!strcmp(ibus_engine_desc_get_name(IBUS_ENGINE_DESC(engines->data)),"shizc"));
        g_list_free(engines);g_object_unref(object);g_variant_unref(variant);
        g_atomic_int_inc(&register_calls);g_dbus_method_invocation_return_value(invocation,NULL);
    } else CHECK(0);
}
static const GDBusInterfaceVTable vtable={daemon_method,NULL,NULL,{0}};
static gpointer daemon_thread(gpointer unused) {
    (void)unused;GError *error=NULL;
    daemon_context=g_main_context_new();g_main_context_push_thread_default(daemon_context);
    GSocket *socket=g_socket_new_from_fd(fd_pair[0],&error);CHECK(socket && !error);
    GSocketConnection *stream=g_socket_connection_factory_create_connection(socket);
    gchar *guid=g_dbus_generate_guid();
    GDBusConnection *connection=g_dbus_connection_new_sync(G_IO_STREAM(stream),guid,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_SERVER|G_DBUS_CONNECTION_FLAGS_DELAY_MESSAGE_PROCESSING,
        NULL,NULL,&error);
    g_free(guid);CHECK(connection && !error);g_object_unref(stream);g_object_unref(socket);
    GDBusNodeInfo *dbus_info=g_dbus_node_info_new_for_xml(daemon_xml,&error);CHECK(dbus_info && !error);
    GDBusNodeInfo *ibus_info=g_dbus_node_info_new_for_xml(ibus_xml,&error);CHECK(ibus_info && !error);
    guint dbus_id=g_dbus_connection_register_object(connection,"/org/freedesktop/DBus",dbus_info->interfaces[0],&vtable,NULL,NULL,&error);CHECK(dbus_id && !error);
    guint ibus_id=g_dbus_connection_register_object(connection,"/org/freedesktop/IBus",ibus_info->interfaces[0],&vtable,NULL,NULL,&error);CHECK(ibus_id && !error);
    daemon_loop=g_main_loop_new(daemon_context,FALSE);
    g_atomic_pointer_set(&server,connection);
    g_dbus_connection_start_message_processing(connection);
    g_main_loop_run(daemon_loop);
    g_dbus_connection_unregister_object(connection,ibus_id);g_dbus_connection_unregister_object(connection,dbus_id);
    g_dbus_node_info_unref(ibus_info);g_dbus_node_info_unref(dbus_info);
    g_dbus_connection_close_sync(connection,NULL,NULL);g_object_unref(connection);
    g_main_loop_unref(daemon_loop);g_main_context_pop_thread_default(daemon_context);g_main_context_unref(daemon_context);
    return NULL;
}
static gboolean timeout(gpointer unused) {(void)unused;timeout_fired=TRUE;g_main_loop_quit(main_loop);return G_SOURCE_REMOVE;}
static void complete(GObject *source,GAsyncResult *result,gpointer unused) {
    (void)unused;reply=g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),result,&reply_error);
    g_main_loop_quit(main_loop);
}
static GVariant *remote_method(const char *path,const char *interface,const char *method,GVariant *args) {
    reply=NULL;reply_error=NULL;timeout_fired=FALSE;
    guint timeout_id=g_timeout_add_seconds(5,timeout,NULL);
    g_dbus_connection_call(g_atomic_pointer_get(&server),":1.77",path,interface,method,args,NULL,
                           G_DBUS_CALL_FLAGS_NONE,4000,NULL,complete,NULL);
    g_main_loop_run(main_loop);if(!timeout_fired)g_source_remove(timeout_id);
    if(reply_error)fprintf(stderr,"%s: %s\n",method,reply_error->message);
    CHECK(!timeout_fired && !reply_error && reply);
    while(g_main_context_pending(NULL))g_main_context_iteration(NULL,FALSE);
    return reply;
}
static gboolean process_key(const char *path,guint key) {
    GVariant *v=remote_method(path,"org.freedesktop.IBus.Engine","ProcessKeyEvent",g_variant_new("(uuu)",key,0u,0u));
    gboolean consumed;g_variant_get(v,"(b)",&consumed);g_variant_unref(v);return consumed;
}
static void received(GDBusConnection *connection,const gchar *sender,const gchar *path,
 const gchar *interface,const gchar *name,GVariant *args,gpointer unused) {
    (void)connection;(void)sender;(void)path;(void)interface;(void)name;(void)unused;
    GVariant *v;g_variant_get(args,"(v)",&v);
    IBusSerializable *object=ibus_serializable_deserialize(v);CHECK(object && IBUS_IS_TEXT(object));
    g_strlcpy(last_commit,IBUS_TEXT(object)->text,sizeof last_commit);++commits;
    g_object_unref(object);g_variant_unref(v);
}
static gboolean stop_daemon(gpointer unused) {(void)unused;g_main_loop_quit(daemon_loop);return G_SOURCE_REMOVE;}
static gboolean close_remote(gpointer unused) {
    (void)unused;CHECK(g_dbus_connection_close_sync(g_atomic_pointer_get(&server),NULL,NULL));
    return G_SOURCE_REMOVE;
}
static void connection_closed(GDBusConnection *connection,gboolean vanished,
                              GError *error,gpointer unused) {
    (void)connection;(void)vanished;(void)error;(void)unused;
    closed_received=TRUE;g_main_loop_quit(main_loop);
}
static void stalled_authentication(void) {
    CHECK(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,fd_pair)==0);
    char error_text[256];CHECK(shizc_sandbox_enter(0,error_text,sizeof error_text)==0);
    GError *error=NULL;GSocket *socket=g_socket_new_from_fd(fd_pair[0],&error);CHECK(socket && !error);
    GSocketConnection *stream=g_socket_connection_factory_create_connection(socket);
    gint64 start=g_get_monotonic_time();
    GDBusConnection *connection=shizc_ibus_connect_stream(G_IO_STREAM(stream),&error);
    gint64 elapsed=g_get_monotonic_time()-start;
    CHECK(!connection && error && error->domain==G_IO_ERROR && error->code==G_IO_ERROR_TIMED_OUT);
    CHECK(elapsed>=4000000 && elapsed<10000000);
    g_clear_error(&error);g_object_unref(stream);g_object_unref(socket);CHECK(close(fd_pair[1])==0);
}
static void run_case(const char *path,int which) {
    scenario=which;CHECK(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,fd_pair)==0);
    char error_text[256];CHECK(shizc_sandbox_enter(0,error_text,sizeof error_text)==0);
    shizc_engine *dictionary=shizc_engine_open(path,NULL,error_text,sizeof error_text);CHECK(dictionary);
    shizc_ibus_use_engine(dictionary);ibus_init();
    GThread *thread=g_thread_new("fixture-ibus",daemon_thread,NULL);
    GError *error=NULL;GSocket *socket=g_socket_new_from_fd(fd_pair[1],&error);CHECK(socket && !error);
    GSocketConnection *stream=g_socket_connection_factory_create_connection(socket);
    GDBusConnection *connection=shizc_ibus_connect_stream(G_IO_STREAM(stream),&error);
    CHECK(connection && !error);g_object_unref(stream);g_object_unref(socket);
    g_dbus_connection_set_exit_on_close(connection,FALSE);
    CHECK(!strcmp(g_dbus_connection_get_unique_name(connection),":1.77"));CHECK(g_atomic_int_get(&hello_calls)==1);
    IBusFactory *factory=shizc_ibus_register(connection,which!=1,shizc_ibus_get_type(),&error);
    if(which>=2) {
        CHECK(!factory && error);
        if(which==2)CHECK(error->domain==G_IO_ERROR && error->code==G_IO_ERROR_EXISTS);
        else CHECK(strstr(error->message,"RequestName failed") && strstr(error->message,"fixture denial"));
        g_clear_error(&error);
    } else {
        CHECK(factory && !error);
        CHECK(g_atomic_int_get(which==1?&register_calls:&request_calls)==1);
        CHECK(shizc_sandbox_seal(error_text,sizeof error_text)==0);
        main_loop=g_main_loop_new(NULL,FALSE);
        guint signal_id=g_dbus_connection_signal_subscribe(g_atomic_pointer_get(&server),NULL,
            "org.freedesktop.IBus.Engine","CommitText",NULL,NULL,G_DBUS_SIGNAL_FLAGS_NONE,received,NULL,NULL);
        GVariant *v=remote_method("/org/freedesktop/IBus/Factory","org.freedesktop.IBus.Factory","CreateEngine",g_variant_new("(s)","shizc"));
        gchar *engine_path=NULL;g_variant_get(v,"(o)",&engine_path);g_variant_unref(v);
        CHECK(engine_path && g_variant_is_object_path(engine_path));
        v=remote_method(engine_path,"org.freedesktop.IBus.Engine","FocusIn",NULL);g_variant_unref(v);
        /* Keep two live engines on the same factory and dictionary. Pending
         * input and the selected conversion belong to their own context. */
        v=remote_method("/org/freedesktop/IBus/Factory","org.freedesktop.IBus.Factory",
            "CreateEngine",g_variant_new("(s)","shizc"));
        gchar *other=NULL;g_variant_get(v,"(o)",&other);g_variant_unref(v);
        CHECK(other && strcmp(engine_path,other));
        v=remote_method(other,"org.freedesktop.IBus.Engine","FocusIn",NULL);g_variant_unref(v);
        CHECK(process_key(engine_path,'n'));
        CHECK(process_key(other,'k'));
        for(const char *p="ihongo";*p;++p) CHECK(process_key(engine_path,(guint)*p));
        CHECK(process_key(engine_path,IBUS_KEY_space));CHECK(process_key(engine_path,IBUS_KEY_Return));
        CHECK(commits==1 && !strcmp(last_commit,"日本語"));
        CHECK(process_key(other,'a'));CHECK(process_key(other,IBUS_KEY_Return));
        CHECK(commits==2 && !strcmp(last_commit,"か"));
        v=remote_method(other,"org.freedesktop.IBus.Service","Destroy",NULL);g_variant_unref(v);
        g_free(other);
        v=remote_method(engine_path,"org.freedesktop.IBus.Service","Destroy",NULL);g_variant_unref(v);
        g_free(engine_path);g_dbus_connection_signal_unsubscribe(g_atomic_pointer_get(&server),signal_id);
        closed_received=FALSE;timeout_fired=FALSE;
        gulong closed_id=g_signal_connect(connection,"closed",G_CALLBACK(connection_closed),NULL);
        guint timeout_id=g_timeout_add_seconds(5,timeout,NULL);
        g_main_context_invoke(daemon_context,close_remote,NULL);
        if(!closed_received)g_main_loop_run(main_loop);
        if(!timeout_fired)g_source_remove(timeout_id);
        CHECK(closed_received && !timeout_fired && g_dbus_connection_is_closed(connection));
        g_signal_handler_disconnect(connection,closed_id);
        g_main_loop_unref(main_loop);ibus_object_destroy(IBUS_OBJECT(factory));g_object_unref(factory);
    }
    g_dbus_connection_close_sync(connection,NULL,NULL);g_object_unref(connection);
    g_main_context_invoke(daemon_context,stop_daemon,NULL);g_thread_join(thread);
    shizc_ibus_use_engine(NULL);shizc_engine_close(dictionary);
}
int main(int argc,char **argv) {
    if(argc!=2){fputs("test_startup DICTIONARY\n",stderr);return 2;}
    for(int i=0;i<5;++i) {
        pid_t child=fork();CHECK(child>=0);
        if(!child){alarm(20);if(i==4)stalled_authentication();else run_case(argv[1],i);_exit(0);}
        int status;CHECK(waitpid(child,&status,0)==child);
        if(!WIFEXITED(status) || WEXITSTATUS(status))fprintf(stderr,"startup scenario %d failed, status=%d\n",i,status);
        CHECK(WIFEXITED(status) && !WEXITSTATUS(status));
    }
    puts("IBus startup: Hello, production RequestName/RegisterComponent, two concurrent engines, conversion/commit, remote closure, duplicate-name, registration-error and 5-second stalled-auth timeout cases passed");
    return 0;
}
