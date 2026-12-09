/* SPDX-License-Identifier: BSD-3-Clause
 * Real IBusEngine D-Bus methods and serialized signals over an authenticated
 * local socketpair. This does not substitute for a graphical desktop test.
 */
#define _GNU_SOURCE
#include "shizc.h"
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wvariadic-macros"
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#endif
#include <ibus.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include "shizc_ibus.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

#define ENGINE_PATH "/org/freedesktop/IBus/Engine/ShizcTest"
#define ENGINE_IFACE "org.freedesktop.IBus.Engine"
static int pairfd[2];
static GDBusConnection *client;
static GMainLoop *loop;
static GVariant *reply;
static GError *call_error;
static gboolean timed_out;
static unsigned commits,preedits,lookups;
static char last_commit[SHIZC_MAX_OUTPUT],last_preedit[SHIZC_MAX_OUTPUT];
static char lookup_selected[SHIZC_MAX_OUTPUT],lookup_page_first[SHIZC_MAX_OUTPUT];
static guint focus_mode,lookup_count,lookup_cursor;
static gboolean preedit_visible;

static void signal_received(GDBusConnection *connection,const gchar *sender,
 const gchar *path,const gchar *interface,const gchar *name,
 GVariant *parameters,gpointer unused) {
    (void)connection;(void)sender;(void)path;(void)interface;(void)unused;
    GVariant *variant=NULL;
    if(!strcmp(name,"CommitText")) {
        g_variant_get(parameters,"(v)",&variant);
        IBusSerializable *object=ibus_serializable_deserialize(variant);
        assert(object && IBUS_IS_TEXT(object));
        g_strlcpy(last_commit,IBUS_TEXT(object)->text,sizeof(last_commit));++commits;
        g_object_unref(object);g_variant_unref(variant);
    } else if(!strcmp(name,"UpdatePreeditText")) {
        guint cursor;
        g_variant_get(parameters,"(vubu)",&variant,&cursor,&preedit_visible,&focus_mode);
        IBusSerializable *object=ibus_serializable_deserialize(variant);
        assert(object && IBUS_IS_TEXT(object));
        g_strlcpy(last_preedit,IBUS_TEXT(object)->text,sizeof(last_preedit));
        assert(cursor<=(guint)g_utf8_strlen(last_preedit,-1));++preedits;
        g_object_unref(object);g_variant_unref(variant);
    } else if(!strcmp(name,"UpdateLookupTable")) {
        gboolean visible;
        g_variant_get(parameters,"(vb)",&variant,&visible);
        IBusSerializable *object=ibus_serializable_deserialize(variant);
        assert(object && IBUS_IS_LOOKUP_TABLE(object) && visible);
        IBusLookupTable *table=IBUS_LOOKUP_TABLE(object);
        lookup_count=ibus_lookup_table_get_number_of_candidates(table);
        lookup_cursor=ibus_lookup_table_get_cursor_pos(table);
        assert(lookup_count && lookup_cursor<lookup_count);
        g_strlcpy(lookup_selected,ibus_lookup_table_get_candidate(table,lookup_cursor)->text,
                  sizeof(lookup_selected));
        guint page=lookup_cursor/ibus_lookup_table_get_page_size(table);
        g_strlcpy(lookup_page_first,ibus_lookup_table_get_candidate(table,
                  page*ibus_lookup_table_get_page_size(table))->text,sizeof(lookup_page_first));
        ++lookups;g_object_unref(object);g_variant_unref(variant);
    }
}
static gpointer client_connect(gpointer unused) {
    (void)unused;GError *error=NULL;
    GSocket *socket=g_socket_new_from_fd(pairfd[1],&error);assert(socket && !error);
    GSocketConnection *stream=g_socket_connection_factory_create_connection(socket);
    client=g_dbus_connection_new_sync(G_IO_STREAM(stream),NULL,
            G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT,NULL,NULL,&error);
    assert(client && !error);g_object_unref(stream);g_object_unref(socket);return NULL;
}
static gboolean timeout(gpointer unused) {
    (void)unused;timed_out=TRUE;g_main_loop_quit(loop);return G_SOURCE_REMOVE;
}
static void complete(GObject *source,GAsyncResult *result,gpointer unused) {
    (void)unused;
    reply=g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),result,&call_error);
    g_main_loop_quit(loop);
}
static GVariant *method(const char *interface,const char *name,GVariant *args) {
    reply=NULL;call_error=NULL;timed_out=FALSE;
    guint timer=g_timeout_add_seconds(5,timeout,NULL);
    g_dbus_connection_call(client,NULL,ENGINE_PATH,interface,name,args,NULL,
                          G_DBUS_CALL_FLAGS_NONE,4000,NULL,complete,NULL);
    g_main_loop_run(loop);
    if(!timed_out) g_source_remove(timer);
    if(call_error) fprintf(stderr,"IBus method %s failed: %s\n",name,call_error->message);
    assert(!timed_out && !call_error && reply);
    while(g_main_context_pending(NULL)) g_main_context_iteration(NULL,FALSE);
    return reply;
}
static gboolean key(guint keyval,guint state) {
    GVariant *r=method(ENGINE_IFACE,"ProcessKeyEvent",g_variant_new("(uuu)",keyval,0u,state));
    gboolean consumed=FALSE;g_variant_get(r,"(b)",&consumed);g_variant_unref(r);return consumed;
}
static void empty_method(const char *name) {
    GVariant *r=method(ENGINE_IFACE,name,NULL);g_variant_unref(r);
}
static void content_type(guint purpose,guint hints) {
    GVariant *r=method("org.freedesktop.DBus.Properties","Set",
        g_variant_new("(ssv)",ENGINE_IFACE,"ContentType",g_variant_new("(uu)",purpose,hints)));
    g_variant_unref(r);
}
static void type(const char *text) {
    for(const unsigned char *p=(const unsigned char*)text;*p;++p) assert(key(*p,0));
}
int main(int argc,char **argv) {
    if(argc!=2) {fputs("test_ibus DICTIONARY\n",stderr);return 2;}
    assert(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pairfd));
    char error_text[256];
    assert(!shizc_sandbox_enter(0,error_text,sizeof(error_text)));
    shizc_engine *dictionary=shizc_engine_open(argv[1],NULL,error_text,sizeof(error_text));
    if(!dictionary) {fprintf(stderr,"dictionary: %s\n",error_text);return 1;}
    shizc_ibus_use_engine(dictionary);
    ibus_init();
    GError *error=NULL;
    GSocket *socket=g_socket_new_from_fd(pairfd[0],&error);assert(socket && !error);
    GSocketConnection *stream=g_socket_connection_factory_create_connection(socket);
    gchar *guid=g_dbus_generate_guid();
    GThread *thread=g_thread_new("ibus-test-peer",client_connect,NULL);
    GDBusConnection *server=g_dbus_connection_new_sync(G_IO_STREAM(stream),guid,
        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_SERVER,NULL,NULL,&error);
    assert(server && !error);g_thread_join(thread);g_free(guid);
    loop=g_main_loop_new(NULL,FALSE);
    guint subscription=g_dbus_connection_signal_subscribe(client,NULL,ENGINE_IFACE,
        NULL,ENGINE_PATH,NULL,G_DBUS_SIGNAL_FLAGS_NONE,signal_received,NULL,NULL);
    assert(!shizc_sandbox_seal(error_text,sizeof(error_text)));
    /* Creation happens after sealing, just as a real IBus factory would do. */
    IBusEngine *engine=ibus_engine_new_with_type(shizc_ibus_get_type(),"shizc",ENGINE_PATH,server);
    assert(engine);g_object_ref_sink(engine);
    empty_method("Enable");empty_method("FocusIn");
    type("kan");
    assert(preedit_visible && !strcmp(last_preedit,"かん"));
    assert(focus_mode==IBUS_ENGINE_PREEDIT_COMMIT);
    assert(!key('a',IBUS_CONTROL_MASK));
    assert(!key('a',IBUS_MOD1_MASK));
    assert(!key('a',IBUS_MOD4_MASK));
    assert(!key('a',IBUS_RELEASE_MASK));
    assert(!strcmp(last_preedit,"かん"));
    assert(key(IBUS_KEY_Return,0));assert(commits==1 && !strcmp(last_commit,"かん"));
    assert(!preedit_visible && !last_preedit[0]);
    type("nihon");assert(key(IBUS_KEY_space,0));
    assert(lookups && lookup_count>1 && lookup_cursor==0);
    char selected[SHIZC_MAX_OUTPUT];g_strlcpy(selected,lookup_selected,sizeof(selected));
    assert(!strcmp(last_preedit,selected));
    assert(key(IBUS_KEY_space,0));assert(lookup_cursor==1);
    assert(key(IBUS_KEY_ISO_Left_Tab,0));assert(lookup_cursor==0);
    assert(!strcmp(last_preedit,selected));
    if(lookup_count>9) {
        empty_method("PageDown");assert(lookup_cursor==9);
        g_strlcpy(selected,lookup_page_first,sizeof(selected));
    }
    GVariant *r=method(ENGINE_IFACE,"CandidateClicked",g_variant_new("(uuu)",0u,1u,0u));
    g_variant_unref(r);assert(commits==2 && !strcmp(last_commit,selected));
    type("gakkou");assert(key(IBUS_KEY_F7,0));assert(!strcmp(last_preedit,"ガッコウ"));
    assert(key(IBUS_KEY_F8,0));assert(!strcmp(last_preedit,"ｶﾞｯｺｳ"));
    assert(key(IBUS_KEY_F10,0));assert(!strcmp(last_preedit,"gakkou"));
    assert(key(IBUS_KEY_Return,0));assert(commits==3 && !strcmp(last_commit,"gakkou"));
    type("na");assert(!strcmp(last_preedit,"な"));empty_method("Reset");
    assert(!preedit_visible && !last_preedit[0]);
    type("n");assert(!strcmp(last_preedit,"ん"));
    /* Verify the focus contract and state isolation, not daemon-side commit UI. */
    assert(focus_mode==IBUS_ENGINE_PREEDIT_COMMIT);
    empty_method("FocusOut");empty_method("FocusIn");
    assert(!preedit_visible && !last_preedit[0] && commits==3);
    content_type(IBUS_INPUT_PURPOSE_PASSWORD,0);
    assert(!key('a',0));assert(!key(IBUS_KEY_Zenkaku_Hankaku,0));
    assert(!preedit_visible && commits==3);
    content_type(IBUS_INPUT_PURPOSE_PIN,0);assert(!key('1',0));
    content_type(IBUS_INPUT_PURPOSE_FREE_FORM,IBUS_INPUT_HINT_PRIVATE);
    type("ka");assert(!strcmp(last_preedit,"か"));
    content_type(IBUS_INPUT_PURPOSE_PASSWORD,0);
    assert(!preedit_visible && !last_preedit[0]);
    content_type(IBUS_INPUT_PURPOSE_FREE_FORM,0);
    assert(key(IBUS_KEY_Zenkaku_Hankaku,0));assert(!key('a',0));
    assert(key(IBUS_KEY_Zenkaku_Hankaku,0));type("ka");
    assert(!strcmp(last_preedit,"か"));empty_method("Disable");
    assert(!preedit_visible && !last_preedit[0]);
    /* Exercise a real Unicode keysym; Enter must commit the displayed hiragana. */
    empty_method("Enable");empty_method("FocusIn");
    assert(key(0x010030abu,0));assert(!strcmp(last_preedit,"か"));
    assert(key(IBUS_KEY_Return,0));assert(commits==4 && !strcmp(last_commit,"か"));
    g_object_unref(engine);
    g_dbus_connection_signal_unsubscribe(client,subscription);
    assert(g_dbus_connection_close_sync(client,NULL,&error));assert(!error);
    g_object_unref(client);g_object_unref(server);g_object_unref(stream);g_object_unref(socket);
    g_main_loop_unref(loop);shizc_ibus_use_engine(NULL);shizc_engine_close(dictionary);
    printf("IBus peer: actual methods/signals, %u preedits, %u commits, %u lookups, password/focus/modifiers passed under sealed sandbox\n",preedits,commits,lookups);
    return 0;
}
