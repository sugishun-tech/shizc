/* SPDX-License-Identifier: BSD-3-Clause
 * Optional real ibus-daemon client. Run through test_desktop.sh, which isolates
 * the bus and starts the production executable from a component descriptor.
 */
#define _POSIX_C_SOURCE 200809L
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wvariadic-macros"
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#endif
#include <ibus.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef struct {
    GMainLoop *loop;
    gboolean result;
    GError *error;
} Call;

typedef struct {
    GMainLoop *loop;
    GString *text;
    unsigned count;
    gboolean waiting;
    gboolean expired;
} Commit;

static int preflight(const char *path) {
    struct sockaddr_un address={.sun_family=AF_UNIX};
    int server=-1,client=-1,peer=-1,saved_error=0;
    if(strlen(path)>=sizeof(address.sun_path)) {
        fputs("SKIP: test Unix socket path is too long\n",stderr);
        return 77;
    }
    memcpy(address.sun_path,path,strlen(path)+1);
    socklen_t length=(socklen_t)(offsetof(struct sockaddr_un,sun_path)+strlen(path)+1);
    server=socket(AF_UNIX,SOCK_STREAM,0);
    if(server<0 || bind(server,(const struct sockaddr*)&address,length)<0 ||
       listen(server,1)<0) goto unavailable;
    client=socket(AF_UNIX,SOCK_STREAM,0);
    if(client<0 || connect(client,(const struct sockaddr*)&address,length)<0)
        goto unavailable;
    peer=accept(server,NULL,NULL);
    if(peer<0) goto unavailable;
    close(peer);close(client);close(server);unlink(path);
    return 0;
unavailable:
    saved_error=errno;
    if(peer>=0) close(peer);
    if(client>=0) close(client);
    if(server>=0) close(server);
    unlink(path);
    fprintf(stderr,"SKIP: native AF_UNIX socket/bind/connect unavailable: %s\n",
            strerror(saved_error));
    return 77;
}

static int write_component(const char *engine,const char *dictionary,const char *path) {
    gchar *engine_arg=g_shell_quote(engine),*dictionary_arg=g_shell_quote(dictionary);
    gchar *command=g_strdup_printf("%s --ibus --dictionary %s",engine_arg,dictionary_arg);
    gchar *xml=g_markup_printf_escaped(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<component><name>org.freedesktop.IBus.Shizc</name>"
        "<description>shizc isolated integration test</description>"
        "<exec>%s</exec><version>test</version><license>BSD-3-Clause</license>"
        "<author>shizc contributors</author><engines><engine>"
        "<name>shizc</name><longname>shizc</longname>"
        "<description>Japanese input</description><language>ja</language>"
        "<license>BSD-3-Clause</license><author>shizc contributors</author>"
        "<layout>default</layout></engine></engines></component>\n",command);
    GError *error=NULL;
    gboolean ok=g_file_set_contents(path,xml,-1,&error);
    if(!ok) fprintf(stderr,"FAIL: writing private component: %s\n",error->message);
    g_clear_error(&error);g_free(xml);g_free(command);
    g_free(dictionary_arg);g_free(engine_arg);
    return ok?0:1;
}

static void engine_done(GObject *source,GAsyncResult *result,gpointer data) {
    Call *call=data;
    IBusEngineDesc *engine=ibus_input_context_get_engine_async_finish(
        IBUS_INPUT_CONTEXT(source),result,&call->error);
    if(engine) {
        g_object_ref_sink(engine);
        call->result=!strcmp(ibus_engine_desc_get_name(engine),"shizc");
        g_object_unref(engine);
    }
    g_main_loop_quit(call->loop);
}

static void select_done(GObject *source,GAsyncResult *result,gpointer data) {
    Call *call=data;
    call->result=ibus_bus_set_global_engine_async_finish(IBUS_BUS(source),result,&call->error);
    g_main_loop_quit(call->loop);
}

static gboolean select_engine(IBusBus *bus,IBusInputContext *context,GMainLoop *loop) {
    /* The daemon defaults to use-global-engine; InputContext.SetEngine is
     * rejected in that mode. This affects only our isolated test daemon. */
    Call call={.loop=loop};
    ibus_bus_set_global_engine_async(bus,"shizc",6000,NULL,select_done,&call);
    g_main_loop_run(loop);
    if(!call.result || call.error) {
        fprintf(stderr,"FAIL: daemon did not create/select shizc%s%s\n",
                call.error?": ":"",call.error?call.error->message:"");
        g_clear_error(&call.error);
        return FALSE;
    }
    call.result=FALSE;
    ibus_input_context_get_engine_async(context,2000,NULL,engine_done,&call);
    g_main_loop_run(loop);
    if(!call.result || call.error) {
        fprintf(stderr,"FAIL: focused context does not use shizc%s%s\n",
                call.error?": ":"",call.error?call.error->message:"");
        g_clear_error(&call.error);
        return FALSE;
    }
    return TRUE;
}

static void key_done(GObject *source,GAsyncResult *result,gpointer data) {
    Call *call=data;
    call->result=ibus_input_context_process_key_event_async_finish(
        IBUS_INPUT_CONTEXT(source),result,&call->error);
    g_main_loop_quit(call->loop);
}

static gboolean key(IBusInputContext *context,GMainLoop *loop,guint keyval) {
    Call call={.loop=loop};
    ibus_input_context_process_key_event_async(context,keyval,0,0,2000,NULL,key_done,&call);
    g_main_loop_run(loop);
    if(!call.result || call.error) {
        fprintf(stderr,"FAIL: ProcessKeyEvent 0x%x%s%s\n",keyval,
                call.error?": ":" was not consumed",call.error?call.error->message:"");
        g_clear_error(&call.error);
        return FALSE;
    }
    return TRUE;
}

static void commit_text(IBusInputContext *context,IBusText *text,gpointer data) {
    (void)context;
    Commit *commit=data;
    g_string_append(commit->text,text->text);++commit->count;
    if(commit->waiting) g_main_loop_quit(commit->loop);
}

static gboolean commit_timeout(gpointer data) {
    Commit *commit=data;
    commit->expired=TRUE;g_main_loop_quit(commit->loop);
    return G_SOURCE_REMOVE;
}

static int run_client(void) {
    if(g_getenv("IBUS_ADDRESS") || !g_getenv("IBUS_ADDRESS_FILE")) {
        fputs("FAIL: test requires the daemon's address file and no IBUS_ADDRESS\n",stderr);
        return 1;
    }
    g_setenv("IBUS_TIMEOUT","2000",TRUE);
    ibus_init();
    IBusBus *bus=ibus_bus_new();
    IBusInputContext *context=NULL;
    Commit commit={.loop=g_main_loop_new(NULL,FALSE),.text=g_string_new(NULL)};
    int status=1;
    if(!ibus_bus_is_connected(bus)) {
        fputs("FAIL: client cannot connect using the daemon's address file\n",stderr);
        goto out;
    }
    context=ibus_bus_create_input_context(bus,"shizc-private-smoke-test");
    if(!context) {fputs("FAIL: CreateInputContext failed\n",stderr);goto out;}
    g_signal_connect(context,"commit-text",G_CALLBACK(commit_text),&commit);
    ibus_input_context_set_capabilities(context,IBUS_CAP_FOCUS|IBUS_CAP_PREEDIT_TEXT|
        IBUS_CAP_AUXILIARY_TEXT|IBUS_CAP_LOOKUP_TABLE|IBUS_CAP_PROPERTY);
    ibus_input_context_focus_in(context);
    if(!select_engine(bus,context,commit.loop)) goto out;
    const unsigned char *input=(const unsigned char*)"nihongo";
    for(;*input;++input) if(!key(context,commit.loop,*input)) goto out;
    if(!key(context,commit.loop,IBUS_KEY_space) ||
       !key(context,commit.loop,IBUS_KEY_Return)) goto out;
    if(!commit.count) {
        commit.waiting=TRUE;
        guint timer=g_timeout_add(2000,commit_timeout,&commit);
        g_main_loop_run(commit.loop);
        commit.waiting=FALSE;
        if(!commit.expired) g_source_remove(timer);
    }
    while(g_main_context_pending(NULL)) g_main_context_iteration(NULL,FALSE);
    if(commit.count!=1 || strcmp(commit.text->str,"日本語")) {
        fprintf(stderr,"FAIL: expected one commit of 日本語; got %u commit(s): %s\n",
                commit.count,commit.text->str);
        goto out;
    }
    puts("PASS: real ibus-daemon spawned shizc --ibus via address file; nihongo -> 日本語");
    status=0;
out:
    if(context) {
        ibus_input_context_focus_out(context);
        ibus_proxy_destroy(IBUS_PROXY(context));g_object_unref(context);
    }
    g_object_unref(bus);g_main_loop_unref(commit.loop);g_string_free(commit.text,TRUE);
    return status;
}

int main(int argc,char **argv) {
    if(argc==3 && !strcmp(argv[1],"--preflight")) return preflight(argv[2]);
    if(argc==5 && !strcmp(argv[1],"--write-component"))
        return write_component(argv[2],argv[3],argv[4]);
    if(argc==1) return run_client();
    fputs("Usage: test_real_ibus [--preflight SOCKET | --write-component ENGINE DICTIONARY XML]\n",stderr);
    return 2;
}
