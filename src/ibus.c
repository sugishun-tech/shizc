/* SPDX-License-Identifier: BSD-3-Clause */
#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include "session.h"
/* IBus public headers use a GNU variadic macro; our code remains ISO C17. */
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "shizc_ibus.h"

#define SHIZC_COMPONENT "org.freedesktop.IBus.Shizc"
#ifndef SHIZC_ICON
#define SHIZC_ICON "/usr/share/icons/hicolor/scalable/apps/shizc.svg"
#endif

typedef struct {
    IBusEngine parent;
    shizc_session *session;
    IBusPropList *properties;
    IBusProperty *mode_property; /* owned by properties */
    gboolean japanese, sensitive;
} ShizcIBus;
typedef struct { IBusEngineClass parent; } ShizcIBusClass;
static shizc_engine *converter;
void shizc_ibus_use_engine(shizc_engine *engine) { converter=engine; }
G_DEFINE_TYPE(ShizcIBus, shizc_ibus, IBUS_TYPE_ENGINE)

static void update_mode(ShizcIBus *self) {
    const char *label=self->japanese?"あ":"A";
    ibus_property_set_label(self->mode_property,ibus_text_new_from_string(label));
    ibus_property_set_symbol(self->mode_property,ibus_text_new_from_string(label));
    ibus_property_set_state(self->mode_property,
                           self->japanese?PROP_STATE_CHECKED:PROP_STATE_UNCHECKED);
    ibus_property_set_sensitive(self->mode_property,!self->sensitive);
    ibus_engine_update_property(IBUS_ENGINE(self),self->mode_property);
}
static void update(ShizcIBus *self) {
    shizc_session *s=self->session;
    IBusEngine *base=IBUS_ENGINE(self);
    if(s->commit[0]) {
        ibus_engine_commit_text(base,ibus_text_new_from_string(s->commit));
        shizc_session_drain(s);
    }
    IBusText *preedit=ibus_text_new_from_string(s->preedit);
    if(s->length) ibus_text_append_attribute(preedit,IBUS_ATTR_TYPE_UNDERLINE,
                                           IBUS_ATTR_UNDERLINE_SINGLE,0,(guint)-1);
    /* IBus commits to the old input context on focus loss; never to a new field. */
    ibus_engine_update_preedit_text_with_mode(base,preedit,(guint)s->preedit_cursor,
                                             s->length!=0,IBUS_ENGINE_PREEDIT_COMMIT);
    if(s->mode==SZ_CONVERTED && s->candidates.count) {
        IBusLookupTable *table=ibus_lookup_table_new(SHIZC_PAGE_SIZE,(guint)s->selected,TRUE,TRUE);
        ibus_lookup_table_set_orientation(table,IBUS_ORIENTATION_VERTICAL);
        for(size_t i=0;i<s->candidates.count;++i)
            ibus_lookup_table_append_candidate(table,ibus_text_new_from_string(s->candidates.items[i].text));
        for(unsigned i=1;i<=SHIZC_PAGE_SIZE;++i) {
            char label[2]={(char)('0'+i),'\0'};
            ibus_lookup_table_append_label(table,ibus_text_new_from_string(label));
        }
        ibus_engine_update_lookup_table(base,table,TRUE);
    } else ibus_engine_hide_lookup_table(base);
    if(s->error[0])
        ibus_engine_update_auxiliary_text(base,ibus_text_new_from_string(s->error),TRUE);
    else ibus_engine_hide_auxiliary_text(base);
}
static void toggle(ShizcIBus *self) {
    if(self->sensitive) return;
    if(self->session->length && shizc_session_commit(self->session)<0) {update(self);return;}
    self->japanese=!self->japanese;
    update(self);update_mode(self);
}
static enum shizc_key key_for(guint keyval) {
    switch(keyval) {
        case IBUS_KEY_space: case IBUS_KEY_KP_Space: case IBUS_KEY_Henkan: return SZ_KEY_SPACE;
        case IBUS_KEY_Return: case IBUS_KEY_KP_Enter: return SZ_KEY_ENTER;
        case IBUS_KEY_Escape: return SZ_KEY_ESCAPE;
        case IBUS_KEY_BackSpace: return SZ_KEY_BACKSPACE;
        case IBUS_KEY_Delete: case IBUS_KEY_KP_Delete: return SZ_KEY_DELETE;
        case IBUS_KEY_Left: case IBUS_KEY_KP_Left: return SZ_KEY_LEFT;
        case IBUS_KEY_Right: case IBUS_KEY_KP_Right: return SZ_KEY_RIGHT;
        case IBUS_KEY_Home: case IBUS_KEY_KP_Home: return SZ_KEY_HOME;
        case IBUS_KEY_End: case IBUS_KEY_KP_End: return SZ_KEY_END;
        case IBUS_KEY_Up: case IBUS_KEY_KP_Up: return SZ_KEY_UP;
        case IBUS_KEY_Down: case IBUS_KEY_KP_Down: return SZ_KEY_DOWN;
        case IBUS_KEY_Page_Up: case IBUS_KEY_KP_Page_Up: return SZ_KEY_PAGE_UP;
        case IBUS_KEY_Page_Down: case IBUS_KEY_KP_Page_Down: return SZ_KEY_PAGE_DOWN;
        case IBUS_KEY_Tab: case IBUS_KEY_ISO_Left_Tab: return SZ_KEY_TAB;
        case IBUS_KEY_F6: return SZ_KEY_F6;
        case IBUS_KEY_F7: return SZ_KEY_F7;
        case IBUS_KEY_F8: return SZ_KEY_F8;
        case IBUS_KEY_F9: return SZ_KEY_F9;
        case IBUS_KEY_F10: case IBUS_KEY_Muhenkan: return SZ_KEY_F10;
        default: return SZ_KEY_TEXT;
    }
}
static gboolean process_key(IBusEngine *base,guint keyval,guint keycode,guint state) {
    (void)keycode;
    ShizcIBus *self=(ShizcIBus*)base;
    if(state&IBUS_RELEASE_MASK) return FALSE;
    unsigned mods=0;
    if((state&IBUS_SHIFT_MASK) || keyval==IBUS_KEY_ISO_Left_Tab) mods|=SZ_MOD_SHIFT;
    if(state&IBUS_CONTROL_MASK) mods|=SZ_MOD_CTRL;
    if(state&IBUS_MOD1_MASK) mods|=SZ_MOD_ALT;
    if(state&(IBUS_SUPER_MASK|IBUS_HYPER_MASK|IBUS_META_MASK|IBUS_MOD4_MASK)) mods|=SZ_MOD_SUPER;
    if(self->sensitive) return FALSE;
    if(!mods && (keyval==IBUS_KEY_Zenkaku_Hankaku || keyval==IBUS_KEY_Hankaku ||
                 keyval==IBUS_KEY_Eisu_toggle)) {toggle(self);return TRUE;}
    if(!mods && (keyval==IBUS_KEY_Hiragana || keyval==IBUS_KEY_Hiragana_Katakana)) {
        self->japanese=TRUE; update_mode(self);
        if(self->session->length) {
            (void)shizc_session_key(self->session,converter,SZ_KEY_F6,0,0);update(self);
        }
        return TRUE;
    }
    if(!self->japanese) return FALSE;
    enum shizc_key key=key_for(keyval);
    uint32_t cp=(uint32_t)ibus_keyval_to_unicode(keyval);
    if(key==SZ_KEY_TEXT && !cp) return FALSE;
    int result=shizc_session_key(self->session,converter,key,cp,mods);
    if(result) update(self);
    return result!=0;
}
static void reset(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    shizc_session_reset(self->session);update(self);
}
static void focus_in(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    guint purpose=0,hints=0;
    ibus_engine_get_content_type(base,&purpose,&hints);
    /* PRIVATE disables learning; this engine never learns. PASSWORD/PIN bypass it. */
    self->sensitive=purpose==IBUS_INPUT_PURPOSE_PASSWORD || purpose==IBUS_INPUT_PURPOSE_PIN;
    ibus_engine_register_properties(base,self->properties);
    update_mode(self);update(self);
}
static void focus_out(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    /* The COMMIT focus policy above is handled by IBus before this callback. */
    shizc_session_reset(self->session);
    ibus_engine_hide_lookup_table(base);
    ibus_engine_hide_auxiliary_text(base);
}
static void enable(IBusEngine *base) {focus_in(base);}
static void disable(IBusEngine *base) {reset(base);}
static void content_type(IBusEngine *base,guint purpose,guint hints) {
    (void)hints;
    ShizcIBus *self=(ShizcIBus*)base;
    gboolean sensitive=purpose==IBUS_INPUT_PURPOSE_PASSWORD || purpose==IBUS_INPUT_PURPOSE_PIN;
    if(sensitive!=self->sensitive) {
        self->sensitive=sensitive;
        shizc_session_reset(self->session);update(self);update_mode(self);
    }
}
static void property_activate(IBusEngine *base,const gchar *name,guint state) {
    (void)state;
    if(!strcmp(name,"InputMode")) toggle((ShizcIBus*)base);
}
static void page_up(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    (void)shizc_session_page(self->session,-1);update(self);
}
static void page_down(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    (void)shizc_session_page(self->session,1);update(self);
}
static void cursor_up(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    (void)shizc_session_key(self->session,converter,SZ_KEY_UP,0,0);update(self);
}
static void cursor_down(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    (void)shizc_session_key(self->session,converter,SZ_KEY_DOWN,0,0);update(self);
}
static void candidate_clicked(IBusEngine *base,guint index,guint button,guint state) {
    (void)state;
    ShizcIBus *self=(ShizcIBus*)base;
    if(self->sensitive || button!=1 || index>=SHIZC_PAGE_SIZE) return;
    size_t absolute=(self->session->selected/SHIZC_PAGE_SIZE)*SHIZC_PAGE_SIZE+index;
    (void)shizc_session_select(self->session,absolute,1);update(self);
}
static void finalize(GObject *object) {
    ShizcIBus *self=(ShizcIBus*)object;
    shizc_session_reset(self->session);g_free(self->session);self->session=NULL;
    g_clear_object(&self->properties);self->mode_property=NULL;
    G_OBJECT_CLASS(shizc_ibus_parent_class)->finalize(object);
}
static void shizc_ibus_class_init(ShizcIBusClass *klass) {
    GObjectClass *object=G_OBJECT_CLASS(klass);object->finalize=finalize;
    IBusEngineClass *engine=IBUS_ENGINE_CLASS(klass);
    engine->process_key_event=process_key;engine->reset=reset;
    engine->focus_in=focus_in;engine->focus_out=focus_out;
    engine->enable=enable;engine->disable=disable;
    engine->set_content_type=content_type;
    engine->property_activate=property_activate;
    engine->page_up=page_up;engine->page_down=page_down;
    engine->cursor_up=cursor_up;engine->cursor_down=cursor_down;
    engine->candidate_clicked=candidate_clicked;
}
static void shizc_ibus_init(ShizcIBus *self) {
    self->session=g_new0(shizc_session,1);self->japanese=TRUE;
    self->properties=ibus_prop_list_new();g_object_ref_sink(self->properties);
    self->mode_property=ibus_property_new("InputMode",PROP_TYPE_TOGGLE,
        ibus_text_new_from_string("あ"),SHIZC_ICON,
        ibus_text_new_from_string("日本語 / ASCII"),TRUE,TRUE,PROP_STATE_CHECKED,NULL);
    ibus_prop_list_append(self->properties,self->mode_property);
}
#ifndef SHIZC_IBUS_NO_MAIN
static void disconnected(IBusBus *bus,gpointer data) {(void)bus;(void)data;ibus_quit();}

static int local_address(const char *address) {
    if(!address || strncmp(address,"unix:",5) || strchr(address,';')) return 0;
    return strstr(address,"path=") || strstr(address,"abstract=");
}
static const char *default_user_dictionary(char *buffer,size_t capacity) {
    const char *config=getenv("XDG_CONFIG_HOME"),*home=getenv("HOME");
    int n;
    if(config && config[0]=='/') n=snprintf(buffer,capacity,"%s/shizc/dictionary.tsv",config);
    else if(home && home[0]=='/') n=snprintf(buffer,capacity,"%s/.config/shizc/dictionary.tsv",home);
    else return NULL;
    if(n<0 || (size_t)n>=capacity || access(buffer,F_OK)) return NULL;
    return buffer;
}
int main(int argc,char **argv) {
    const char *dictionary=SHIZC_DATA_DIR "/shizc.dat",*user_dictionary=NULL;
    gboolean by_ibus=FALSE,explicit_user=FALSE;
    char user_path[4096],error[256];
    for(int i=1;i<argc;++i) {
        if(!strcmp(argv[i],"--ibus")) by_ibus=TRUE;
        else if(!strcmp(argv[i],"--dictionary") && i+1<argc) dictionary=argv[++i];
        else if(!strcmp(argv[i],"--user-dictionary") && i+1<argc) {user_dictionary=argv[++i];explicit_user=TRUE;}
        else if(!strcmp(argv[i],"--version")) {puts("shizc " SHIZC_VERSION);return 0;}
        else if(!strcmp(argv[i],"--help")) {
            puts("ibus-engine-shizc [--ibus] [--dictionary FILE] [--user-dictionary FILE]");return 0;
        } else {fputs("shizc: invalid command-line option\n",stderr);return 2;}
    }
    if(!explicit_user) user_dictionary=default_user_dictionary(user_path,sizeof(user_path));
    /* Local implementations only: no VFS, proxy, TLS, or settings helper modules. */
    if(setenv("GIO_USE_VFS","local",1) || setenv("GSETTINGS_BACKEND","memory",1) ||
       setenv("GIO_USE_PROXY_RESOLVER","dummy",1) || setenv("GIO_USE_TLS","dummy",1)) {
        fputs("shizc: cannot configure local I/O\n",stderr);return 1;
    }
    if(shizc_sandbox_enter(0,error,sizeof(error))) {fprintf(stderr,"shizc: %s\n",error);return 1;}
    converter=shizc_engine_open(dictionary,user_dictionary,error,sizeof(error));
    if(!converter) {fprintf(stderr,"shizc: %s\n",error);return 1;}
    ibus_init();
    const char *address=ibus_get_address(),*session_address=getenv("DBUS_SESSION_BUS_ADDRESS");
    if(!local_address(address) || (session_address && !local_address(session_address))) {
        fputs("shizc: an existing local UNIX IBus/D-Bus connection is required\n",stderr);
        shizc_engine_close(converter);return 1;
    }
    IBusBus *bus=ibus_bus_new();
    if(!bus || !ibus_bus_is_connected(bus)) {
        fputs("shizc: cannot connect to the local IBus daemon\n",stderr);
        if(bus) g_object_unref(bus);
        shizc_engine_close(converter);return 1;
    }
    g_signal_connect(bus,"disconnected",G_CALLBACK(disconnected),NULL);
    IBusFactory *factory=ibus_factory_new(ibus_bus_get_connection(bus));
    ibus_factory_add_engine(factory,"shizc",shizc_ibus_get_type());
    gboolean registered=FALSE;
    if(by_ibus) {
        guint32 reply=ibus_bus_request_name(bus,SHIZC_COMPONENT,IBUS_BUS_NAME_FLAG_DO_NOT_QUEUE);
        registered=reply==IBUS_BUS_REQUEST_NAME_REPLY_PRIMARY_OWNER;
    } else {
        IBusComponent *component=ibus_component_new(SHIZC_COMPONENT,"shizc Japanese input",
            SHIZC_VERSION,"BSD-3-Clause","shizc contributors","","","");
        IBusEngineDesc *desc=ibus_engine_desc_new("shizc","shizc","Offline Japanese input",
            "ja","BSD-3-Clause","shizc contributors",SHIZC_ICON,"default");
        ibus_component_add_engine(component,desc);
        registered=ibus_bus_register_component(bus,component);
        g_object_unref(component);
    }
    if(!registered || shizc_sandbox_seal(error,sizeof(error))) {
        fputs("shizc: registration or sandbox sealing failed\n",stderr);
        g_object_unref(factory);g_object_unref(bus);shizc_engine_close(converter);return 1;
    }
    ibus_main();
    g_object_unref(factory);g_object_unref(bus);shizc_engine_close(converter);
    return 0;
}

#endif /* SHIZC_IBUS_NO_MAIN */
