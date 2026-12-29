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
#include <unistd.h>

#if defined(__SANITIZE_ADDRESS__)
#define SHIZC_TEST_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SHIZC_TEST_ASAN 1
#endif
#endif
#ifdef SHIZC_TEST_ASAN
/* ASan intentionally retains freed allocations in its quarantine. RSS is not
 * a leak metric in that build; measure live allocations with its public ABI. */
extern size_t __sanitizer_get_current_allocated_bytes(void);
#endif

#define ENGINE_PATH "/org/freedesktop/IBus/Engine/ShizcTest"
#define ENGINE_IFACE "org.freedesktop.IBus.Engine"
static int pairfd[2];
static GDBusConnection *client;
static GMainLoop *loop;
static GVariant *reply;
static GError *call_error;
static gboolean timed_out;
static unsigned commits,preedits,lookups,signals;
static char last_commit[SHIZC_MAX_OUTPUT],last_preedit[SHIZC_MAX_OUTPUT];
static char lookup_selected[SHIZC_MAX_OUTPUT],lookup_page_first[SHIZC_MAX_OUTPUT];
static char lookup_second[SHIZC_MAX_OUTPUT],lookup_tenth[SHIZC_MAX_OUTPUT];
static guint focus_mode,lookup_count,lookup_cursor;
static gboolean preedit_visible,lookup_visible,auxiliary_visible;
static guint preedit_cursor;

static void signal_received(GDBusConnection *connection,const gchar *sender,
 const gchar *path,const gchar *interface,const gchar *name,
 GVariant *parameters,gpointer unused) {
    (void)connection;(void)sender;(void)path;(void)interface;(void)unused;
    ++signals;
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
        preedit_cursor=cursor;
        assert(cursor<=(guint)g_utf8_strlen(last_preedit,-1));++preedits;
        g_object_unref(object);g_variant_unref(variant);
    } else if(!strcmp(name,"UpdateAuxiliaryText")) {
        g_variant_get_child(parameters,1,"b",&auxiliary_visible);
    } else if(!strcmp(name,"HideAuxiliaryText")) {
        auxiliary_visible=FALSE;
    } else if(!strcmp(name,"HideLookupTable")) {
        lookup_visible=FALSE;
    } else if(!strcmp(name,"UpdateLookupTable")) {
        lookup_visible=TRUE;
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
        if(!lookup_cursor && lookup_count>9) {
            g_strlcpy(lookup_second,ibus_lookup_table_get_candidate(table,1)->text,sizeof(lookup_second));
            g_strlcpy(lookup_tenth,ibus_lookup_table_get_candidate(table,9)->text,sizeof(lookup_tenth));
        }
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
static void panel_mode(guint state) {
    GVariant *r=method(ENGINE_IFACE,"PropertyActivate",g_variant_new("(su)","InputMode",state));
    g_variant_unref(r);
}
static void content_type(guint purpose,guint hints) {
    GVariant *r=method("org.freedesktop.DBus.Properties","Set",
        g_variant_new("(ssv)",ENGINE_IFACE,"ContentType",g_variant_new("(uu)",purpose,hints)));
    g_variant_unref(r);
}
static void type(const char *text) {
    for(const unsigned char *p=(const unsigned char*)text;*p;++p) assert(key(*p,0));
}
static void shifted(const char *text) {
    assert(!key(IBUS_KEY_Shift_L,0));
    for(const unsigned char *p=(const unsigned char*)text;*p;++p) {
        assert(key(*p,IBUS_SHIFT_MASK));
        assert(!key(*p,IBUS_SHIFT_MASK|IBUS_RELEASE_MASK));
    }
    assert(!key(IBUS_KEY_Shift_L,IBUS_SHIFT_MASK|IBUS_RELEASE_MASK));
}
/* Check the observable state after both halves of every physical keystroke.
 * A release must neither repeat a commit nor advance the lookup selection. */
static void stroke(guint sym,guint state,gboolean handled,const char *text,
                   guint cursor,int candidate,const char *commit) {
    unsigned before=commits;
    for(unsigned release=0;release<=1;++release) {
        assert(key(sym,state|(release?IBUS_RELEASE_MASK:0))==(release?FALSE:handled));
        assert(!strcmp(last_preedit,text) && preedit_cursor==cursor);
        assert(preedit_visible==(*text!=0) && lookup_visible==(candidate>=0));
        if(candidate>=0) {
            assert(lookup_count>(guint)candidate && lookup_cursor==(guint)candidate);
            assert(!strcmp(lookup_selected,text));
        }
        assert(commits==before+(commit!=NULL));
        if(commit) assert(!strcmp(last_commit,commit));
    }
}
static void event_trace(void) {
    stroke(IBUS_KEY_space,0,TRUE,"",0,-1,"　");
    stroke(IBUS_KEY_space,IBUS_SHIFT_MASK,TRUE,"",0,-1," ");
    stroke(IBUS_KEY_Henkan,0,FALSE,"",0,-1,NULL);
    stroke(IBUS_KEY_yen,0,TRUE,"￥",1,-1,NULL);
    stroke(IBUS_KEY_Return,0,TRUE,"",0,-1,"￥");
    unsigned before=commits;
    stroke('k',0,TRUE,"k",1,-1,NULL);
    stroke('a',0,TRUE,"か",1,-1,NULL);
    stroke('n',0,TRUE,"かn",2,-1,NULL);
    stroke(IBUS_KEY_Left,0,TRUE,"かn",1,-1,NULL);
    stroke(IBUS_KEY_Right,0,TRUE,"かn",2,-1,NULL);
    unsigned before_return=signals;
    stroke(IBUS_KEY_Return,0,TRUE,"",0,-1,"かん");
    assert(signals==before_return+2); /* commit and preedit, no redundant hides */
    stroke(IBUS_KEY_Return,0,FALSE,"",0,-1,NULL);
    type("nihongo");
    stroke(IBUS_KEY_space,0,TRUE,"日本語",3,0,NULL);
    /* Compare navigation with the first serialized list even after a
     * dictionary update changes the actual second or tenth surface. */
    assert(lookup_count>9);
    stroke(IBUS_KEY_space,0,TRUE,lookup_second,(guint)g_utf8_strlen(lookup_second,-1),1,NULL);
    stroke(IBUS_KEY_space,IBUS_SHIFT_MASK,TRUE,"日本語",3,0,NULL);
    stroke(IBUS_KEY_Page_Down,0,TRUE,lookup_tenth,(guint)g_utf8_strlen(lookup_tenth,-1),9,NULL);
    stroke(IBUS_KEY_Page_Up,0,TRUE,"日本語",3,0,NULL);
    stroke(IBUS_KEY_Escape,0,TRUE,"にほんご",4,-1,NULL);
    stroke(IBUS_KEY_space,0,TRUE,"日本語",3,0,NULL);
    stroke('1',0,TRUE,"",0,-1,"日本語");
    /* An auto-repeat stream can contain many downs before one release. */
    char repeated[128*3+1]={0};
    for(unsigned i=0;i<128;++i) {
        memcpy(repeated+i*3,"あ",3);
        assert(key('a',0) && !strcmp(last_preedit,repeated));
        assert(preedit_cursor==i+1 && !lookup_visible && commits==before+2);
    }
    assert(!key('a',IBUS_RELEASE_MASK) && !strcmp(last_preedit,repeated));
    stroke(IBUS_KEY_Escape,0,TRUE,"",0,-1,NULL);
    type("ka");empty_method("FocusOut");
    assert(!key('a',0) && !key(IBUS_KEY_Return,0));
    empty_method("FocusIn");
    stroke(IBUS_KEY_Return,0,FALSE,"",0,-1,NULL);
    empty_method("Disable");
    assert(!key('b',0) && !key(IBUS_KEY_Return,0));
    empty_method("Enable");empty_method("FocusIn");
    /* The Japanese key and US grave occupy the same physical position.
     * A keysym, never the backend-specific keycode alone, selects the mode. */
    stroke(IBUS_KEY_Zenkaku,0,TRUE,"",0,-1,NULL);
    stroke(IBUS_KEY_grave,0,FALSE,"",0,-1,NULL);
    stroke(IBUS_KEY_Hankaku,0,TRUE,"",0,-1,NULL);
    stroke(IBUS_KEY_grave,0,TRUE,"｀",1,-1,NULL);
    stroke(IBUS_KEY_Escape,0,TRUE,"",0,-1,NULL);
    stroke(IBUS_KEY_Zenkaku_Hankaku,IBUS_CONTROL_MASK,FALSE,"",0,-1,NULL);
    shifted("G");
    assert(!key(IBUS_KEY_Shift_L,0));
    assert(!key(IBUS_KEY_Shift_R,IBUS_SHIFT_MASK));
    assert(!key(IBUS_KEY_Shift_L,IBUS_SHIFT_MASK|IBUS_RELEASE_MASK));
    assert(!key(IBUS_KEY_Shift_R,IBUS_SHIFT_MASK|IBUS_RELEASE_MASK));
    stroke('a',0,TRUE,"Ga",2,-1,NULL);
    stroke(IBUS_KEY_Escape,0,TRUE,"",0,-1,NULL);
    type("nihongo");assert(key(IBUS_KEY_space,0));
    content_type(IBUS_INPUT_PURPOSE_PIN,0);
    stroke('1',0,FALSE,"",0,-1,NULL);
    stroke(IBUS_KEY_Return,0,FALSE,"",0,-1,NULL);
    content_type(IBUS_INPUT_PURPOSE_FREE_FORM,0);
    stroke(IBUS_KEY_Return,0,FALSE,"",0,-1,NULL);
    assert(commits==before+2);

    /* Fast rollover: the o was pressed BEFORE Shift. Its late release
     * must not turn this Shift tap into a chord and leave ASCII latched. */
    shifted("G");
    assert(key('o',0));
    assert(!key(IBUS_KEY_Shift_L,0));
    assert(!key('o',IBUS_SHIFT_MASK|IBUS_RELEASE_MASK));
    assert(key(IBUS_KEY_Shift_L,IBUS_SHIFT_MASK|IBUS_RELEASE_MASK));
    type("ka");
    stroke(IBUS_KEY_Return,0,TRUE,"",0,-1,"Goか");

    /* Repeated panel notifications must not flip the input mode again. */
    type("kan");
    panel_mode(PROP_STATE_CHECKED);
    assert(commits==before+3 && !strcmp(last_preedit,"かn"));
    panel_mode(PROP_STATE_UNCHECKED);
    panel_mode(PROP_STATE_UNCHECKED);
    assert(commits==before+4 && !strcmp(last_commit,"かん") && !key('a',0));
    panel_mode(PROP_STATE_CHECKED);

    stroke(IBUS_KEY_KP_Tab,0,FALSE,"",0,-1,NULL);
    stroke(IBUS_KEY_ISO_Enter,0,FALSE,"",0,-1,NULL);
    type("nihongo");
    stroke(IBUS_KEY_KP_Tab,0,TRUE,"日本語",3,0,NULL);
    stroke(IBUS_KEY_ISO_Enter,0,TRUE,"",0,-1,"日本語");

    /* Direct half-width input remains editable across all five previews. */
    stroke(0x0100ff76u,0,TRUE,"ｶ",1,-1,NULL);
    stroke(0x0100ff9eu,0,TRUE,"ｶﾞ",2,-1,NULL);
    stroke(IBUS_KEY_F6,0,TRUE,"が",1,-1,NULL);
    stroke(IBUS_KEY_F7,0,TRUE,"ガ",1,-1,NULL);
    stroke(IBUS_KEY_F8,0,TRUE,"ｶﾞ",2,-1,NULL);
    stroke(IBUS_KEY_F9,0,TRUE,"ｇａ",2,-1,NULL);
    stroke(IBUS_KEY_F10,0,TRUE,"ga",2,-1,NULL);
    stroke(IBUS_KEY_Escape,0,TRUE,"ｶﾞ",2,-1,NULL);
    stroke(IBUS_KEY_Return,0,TRUE,"",0,-1,"ｶﾞ");

    /* The panel cursor must stay before the literal K on both key edges. */
    shifted("K");
    stroke(IBUS_KEY_Home,0,TRUE,"K",0,-1,NULL);
    stroke('w',0,TRUE,"wK",1,-1,NULL);
    stroke('w',0,TRUE,"っK",1,-1,NULL);
    stroke(IBUS_KEY_Left,0,TRUE,"っK",0,-1,NULL);
    stroke('a',0,TRUE,"あっK",1,-1,NULL);
    stroke(IBUS_KEY_Return,0,TRUE,"",0,-1,"あっK");
}
/* Queue multiple requests before reading replies. The ordinary stroke()
 * helper waits for each reply, so it cannot exercise a backlog of keys. */
static guint outstanding;
static void burst_done(GObject *source,GAsyncResult *result,gpointer data) {
    GError *error=NULL;
    GVariant *r=g_dbus_connection_call_finish(G_DBUS_CONNECTION(source),result,&error);
    if(error) g_error("burst: %s",error->message);
    gboolean consumed;
    g_variant_get(r,"(b)",&consumed);
    g_variant_unref(r);
    assert(consumed==GPOINTER_TO_INT(data));
    if(!--outstanding) g_main_loop_quit(loop);
}
static void send_key(guint sym,guint state,gboolean handled) {
    ++outstanding;
    g_dbus_connection_call(client,NULL,ENGINE_PATH,ENGINE_IFACE,"ProcessKeyEvent",
        g_variant_new("(uuu)",sym,0u,state),G_VARIANT_TYPE("(b)"),
        G_DBUS_CALL_FLAGS_NONE,4000,NULL,burst_done,GINT_TO_POINTER(handled));
}
static void drain_burst(void) {
    if(outstanding) g_main_loop_run(loop);
    while(g_main_context_pending(NULL)) g_main_context_iteration(NULL,FALSE);
}
static void limit_recovery(void) {
    /* Finalizing the trailing n would exceed the conversion byte limit.
     * A held key must neither discard text nor wedge subsequent editing. */
    unsigned before=commits;
    GString *expected=g_string_new(NULL);
    for(unsigned i=0;i<340;++i) {
        send_key('a',0,TRUE);
        g_string_append(expected,"あ");
    }
    send_key('k',0,TRUE);send_key('s',0,TRUE);send_key('n',0,TRUE);
    g_string_append(expected,"ksn");
    for(unsigned i=0;i<32;++i) send_key(IBUS_KEY_space,0,TRUE);
    drain_burst();
    assert(auxiliary_visible && !lookup_visible && !strcmp(last_preedit,expected->str));
    assert(key(IBUS_KEY_BackSpace,0) && !auxiliary_visible);
    g_string_truncate(expected,expected->len-1);
    assert(key(IBUS_KEY_Return,0) && !strcmp(last_commit,expected->str));
    assert(commits==before+1 && !preedit_visible);
    type("nihongo");
    assert(key(IBUS_KEY_space,0) && key(IBUS_KEY_Return,0));
    assert(commits==before+2 && !strcmp(last_commit,"日本語") && !lookup_visible);
    g_string_free(expected,TRUE);
}
static void random_bursts(void) {
    /* Complete chunks have known outputs independent of their neighbours. */
    static const char *const chunks[][2]={
        {"a","あ"},{"kyo","きょ"},{"shi","し"},{"nn","ん"},{"tta","った"},
        {"ga","が"},{"z.","…"},{"zh","←"},{"-","ー"},{",","、"},{"9","９"},
        {"カ","か"},{"あ","あ"},{"語","語"},{"Ａ","Ａ"},{"ｶ","ｶ"},
        {"π","π"},{"🙂","🙂"},{"𠮷","𠮷"},{"が","が"}
    };
    guint64 seed=20261222;
    const char *value=g_getenv("SHIZC_TEST_SEED");
    if(value) assert(g_ascii_string_to_unsigned(value,10,0,G_MAXUINT32,&seed,NULL));
    GRand *random=g_rand_new_with_seed((guint32)seed);
    unsigned events=0,before=commits;
    gint64 slowest=0;
    for(unsigned round=0;round<128;++round) {
        GString *expected=g_string_new(NULL);
        gint count=g_rand_int_range(random,4,40);
        for(gint j=0;j<count;++j) {
            gint k=g_rand_int_range(random,0,G_N_ELEMENTS(chunks));
            g_string_append(expected,chunks[k][1]);
            for(const char *p=chunks[k][0];*p;p=g_utf8_next_char(p)) {
                guint sym=g_utf8_get_char(p);
                if(sym>=128) sym|=0x01000000u;
                send_key(sym,0,TRUE);
                send_key(sym,IBUS_RELEASE_MASK,FALSE);
                /* Alternate full bursts with partial batches and slower typing. */
                if(round%4==0 && g_rand_int_range(random,0,5)==0) {
                    events+=outstanding;
                    drain_burst();
                    g_usleep(g_rand_int_range(random,1,round%32?5:51)*1000u);
                }
            }
        }
        if(round%3==0) {
            send_key(IBUS_KEY_space,0,TRUE);
            send_key(IBUS_KEY_Down,0,TRUE);
            send_key(IBUS_KEY_Escape,0,TRUE);
        } else {
            send_key('x',0,TRUE);
            send_key(IBUS_KEY_BackSpace,0,TRUE);
            send_key(IBUS_KEY_Left,0,TRUE);
            send_key(IBUS_KEY_Right,0,TRUE);
        }
        send_key('c',IBUS_CONTROL_MASK,FALSE);
        send_key(IBUS_KEY_Return,0,TRUE);
        send_key(IBUS_KEY_Return,IBUS_RELEASE_MASK,FALSE);
        events+=outstanding;
        gint64 start=g_get_monotonic_time();
        drain_burst();
        gint64 elapsed=g_get_monotonic_time()-start;
        if(elapsed>slowest) slowest=elapsed;
        if(commits!=before+round+1 || strcmp(last_commit,expected->str) ||
           preedit_visible || lookup_visible)
            g_error("seed=%u round=%u expected [%s] got [%s]",
                    (unsigned)seed,round,expected->str,last_commit);
        g_string_free(expected,TRUE);
    }
    g_rand_free(random);
    printf("IBus bursts: seed=%u events=%u commits=%u longest final batch=%.3f ms\n",
           (unsigned)seed,events,commits-before,slowest/1000.0);
}
static size_t resident_kib(void) {
    FILE *f=fopen("/proc/self/statm","r");
    if(!f) return 0;
    unsigned long pages=0,resident=0;
    int fields=fscanf(f,"%lu %lu",&pages,&resident);
    fclose(f);
    return fields==2?(size_t)resident*(size_t)sysconf(_SC_PAGESIZE)/1024u:0;
}
int main(int argc,char **argv) {
    if(argc!=2) {fputs("test_ibus DICTIONARY\n",stderr);return 2;}
    alarm(90); /* Bound initial authentication as well as later IPC. */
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
    assert(preedit_visible && !strcmp(last_preedit,"かn"));
    assert(focus_mode==IBUS_ENGINE_PREEDIT_COMMIT);
    assert(!key('a',IBUS_CONTROL_MASK));
    assert(!key('a',IBUS_MOD1_MASK));
    assert(!key('a',IBUS_MOD4_MASK));
    assert(!key('a',IBUS_RELEASE_MASK));
    assert(!strcmp(last_preedit,"かn"));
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
    type("n");assert(!strcmp(last_preedit,"n"));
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
    /* Mozc's default temporary ASCII mode, including physical modifier events. */
    shifted("G");type("oogle");assert(!strcmp(last_preedit,"Google"));
    assert(commits==4);
    assert(!key(IBUS_KEY_Shift_R,0));
    assert(key(IBUS_KEY_Shift_R,IBUS_SHIFT_MASK|IBUS_RELEASE_MASK));
    type("ka");assert(!strcmp(last_preedit,"Googleか"));
    assert(commits==4);assert(key(IBUS_KEY_Return,0));
    assert(commits==5 && !strcmp(last_commit,"Googleか"));
    type("kana");shifted("ABC");type("ka");
    assert(!strcmp(last_preedit,"かなABCか") && commits==5);
    assert(key(IBUS_KEY_Return,0));assert(commits==6);
    /* A shortcut chord is not a bare Shift tap, even if modifiers release
     * before Shift. Stray releases after focus changes must not switch modes. */
    shifted("A");
    assert(!key(IBUS_KEY_Shift_L,0));
    assert(!key(IBUS_KEY_Control_L,IBUS_SHIFT_MASK));
    assert(!key(IBUS_KEY_Control_L,IBUS_SHIFT_MASK|IBUS_CONTROL_MASK|IBUS_RELEASE_MASK));
    assert(!key(IBUS_KEY_Shift_L,IBUS_SHIFT_MASK|IBUS_RELEASE_MASK));
    type("bc");assert(!strcmp(last_preedit,"Abc"));
    empty_method("Reset");
    assert(key('A',IBUS_LOCK_MASK));assert(!strcmp(last_preedit,"あ"));
    empty_method("Reset");
    assert(key('a',IBUS_LOCK_MASK|IBUS_SHIFT_MASK));assert(!strcmp(last_preedit,"a"));
    assert(key('b',IBUS_LOCK_MASK|IBUS_SHIFT_MASK));assert(!strcmp(last_preedit,"ab"));
    assert(key('K',IBUS_LOCK_MASK));assert(key('A',IBUS_LOCK_MASK));
    assert(!strcmp(last_preedit,"abか"));
    empty_method("Reset");
    /* Toggle still works with CapsLock and a Shift-only gesture never commits. */
    assert(key(IBUS_KEY_Zenkaku_Hankaku,IBUS_LOCK_MASK));assert(!key('A',IBUS_LOCK_MASK));
    assert(key(IBUS_KEY_Zenkaku_Hankaku,IBUS_LOCK_MASK));
    shifted("A");
    assert(!key(IBUS_KEY_Shift_L,0));
    empty_method("FocusOut");empty_method("FocusIn");
    shifted("B");
    assert(!key(IBUS_KEY_Shift_R,IBUS_SHIFT_MASK|IBUS_RELEASE_MASK));
    type("ka");assert(!strcmp(last_preedit,"Bka"));
    empty_method("Reset");
    /* A cached preedit must be republished after focus, and a commit followed
     * by an identical preedit must not leave the client display empty. */
    type("a");assert(key(IBUS_KEY_F6,0));
    unsigned prior_preedits=preedits,prior_commits=commits;
    type("a");assert(commits==prior_commits+1 && !strcmp(last_commit,"あ"));
    assert(preedits>prior_preedits && preedit_visible && !strcmp(last_preedit,"あ"));
    empty_method("Reset");
    type("ka");assert(key(IBUS_KEY_Home,0));
    unsigned before_idle=signals;
    for(unsigned i=0;i<32;++i) {
        assert(key(IBUS_KEY_Home,0));empty_method("PageDown");
    }
    assert(signals==before_idle); /* no redundant redraw IPC for unchanged UI */
    empty_method("Reset");
    event_trace();
    limit_recovery();
    random_bursts();
    /* Sustained real D-Bus dispatch catches lifetime errors and leaks in UI
     * objects. It is still not a graphical compositor/physical-keyboard test. */
    size_t rss_before=resident_kib();
#ifdef SHIZC_TEST_ASAN
    size_t live_before=__sanitizer_get_current_allocated_bytes()/1024u;
#endif
    gint64 started=g_get_monotonic_time();
    unsigned stress_commits=commits;
    for(unsigned i=0;i<1000;++i) {
        type("ka");assert(key(IBUS_KEY_Return,0));assert(!strcmp(last_commit,"か"));
        if(i%4==0) {
            type("nihongo");assert(key(IBUS_KEY_space,0));
            assert(key(IBUS_KEY_Down,0));assert(key(IBUS_KEY_Up,0));
            assert(key(IBUS_KEY_Return,0));assert(!strcmp(last_commit,"日本語"));
        }
        if(i%20==0) {
            type("a");content_type(IBUS_INPUT_PURPOSE_PASSWORD,0);
            assert(!preedit_visible && !key('b',0));
            content_type(IBUS_INPUT_PURPOSE_FREE_FORM,0);
            empty_method("FocusOut");empty_method("FocusIn");
        }
    }
    assert(commits==stress_commits+1250);
    size_t rss_after=resident_kib();
    /* Allow GLib allocator/thread bookkeeping; leaked per-key tables or text
     * must not grow without bound across this bounded event workload. */
#ifdef SHIZC_TEST_ASAN
    size_t live_after=__sanitizer_get_current_allocated_bytes()/1024u;
    assert(live_after<=live_before+16384u);
    printf("IBus ASan live allocations: before=%zu KiB after=%zu KiB (RSS includes quarantine)\n",
           live_before,live_after);
#else
    assert(!rss_before || !rss_after || rss_after<=rss_before+16384u);
#endif
    printf("IBus stress: 1250 commits, %.3f seconds, RSS before=%zu KiB after=%zu KiB\n",
           (g_get_monotonic_time()-started)/1e6,rss_before,rss_after);
    g_object_unref(engine);
    g_dbus_connection_signal_unsubscribe(client,subscription);
    assert(g_dbus_connection_close_sync(client,NULL,&error));assert(!error);
    g_object_unref(client);g_object_unref(server);g_object_unref(stream);g_object_unref(socket);
    g_main_loop_unref(loop);shizc_ibus_use_engine(NULL);shizc_engine_close(dictionary);
    printf("IBus peer: actual methods/signals, %u preedits, %u commits, %u lookups, Shift/Caps/password/focus/stress passed under sealed sandbox\n",preedits,commits,lookups);
    return 0;
}
