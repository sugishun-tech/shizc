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
#include "shizc_startup.h"

#define SHIZC_COMPONENT "org.freedesktop.IBus.Shizc"
#ifndef SHIZC_ICON
#define SHIZC_ICON "/usr/share/icons/hicolor/scalable/apps/shizc.svg"
#endif

typedef struct {
    IBusEngine parent;
    shizc_session *session;
    IBusPropList *properties;
    IBusProperty *mode_property; /* owned by properties */
    IBusText *preedit_text, *auxiliary_text;
    IBusLookupTable *lookup_table;
    guint preedit_cursor, shift_keys;
    gboolean ui_valid, preedit_visible, shift_tap;
    gboolean japanese, sensitive, focused, disabled;
} ShizcIBus;
typedef struct { IBusEngineClass parent; } ShizcIBusClass;
static shizc_engine *converter;
void shizc_ibus_use_engine(shizc_engine *engine) { converter=engine; }
G_DEFINE_TYPE(ShizcIBus, shizc_ibus, IBUS_TYPE_ENGINE)

static void update_mode(ShizcIBus *self) {
    const char *label=self->japanese && !self->session->temporary_ascii?"あ":"A";
    if(!strcmp(ibus_property_get_label(self->mode_property)->text,label) &&
       ibus_property_get_state(self->mode_property)==
           (self->japanese?PROP_STATE_CHECKED:PROP_STATE_UNCHECKED) &&
       ibus_property_get_sensitive(self->mode_property)==!self->sensitive) return;
    ibus_property_set_label(self->mode_property,ibus_text_new_from_string(label));
    ibus_property_set_symbol(self->mode_property,ibus_text_new_from_string(label));
    ibus_property_set_state(self->mode_property,
                           self->japanese?PROP_STATE_CHECKED:PROP_STATE_UNCHECKED);
    ibus_property_set_sensitive(self->mode_property,!self->sensitive);
    ibus_engine_update_property(IBUS_ENGINE(self),self->mode_property);
}
static void forget_ui(ShizcIBus *self) {
    g_clear_object(&self->preedit_text);
    g_clear_object(&self->auxiliary_text);
    g_clear_object(&self->lookup_table);
    self->ui_valid=FALSE;
}
static gboolean same_candidates(IBusLookupTable *table,const shizc_result *candidates) {
    if(!table || ibus_lookup_table_get_number_of_candidates(table)!=candidates->count)
        return FALSE;
    for(size_t i=0;i<candidates->count;++i)
        if(strcmp(ibus_lookup_table_get_candidate(table,(guint)i)->text,
                  candidates->items[i].text)) return FALSE;
    return TRUE;
}
static void update(ShizcIBus *self) {
    shizc_session *s=self->session;
    IBusEngine *base=IBUS_ENGINE(self);
    gboolean force=!self->ui_valid;
    if(s->commit[0]) {
        ibus_engine_commit_text(base,ibus_text_new_from_string(s->commit));
        shizc_session_drain(s);
        /* A commit can clear the client's UI even if the next preedit happens
         * to contain the same text. Always republish after a commit. */
        force=TRUE;
    }
    gboolean visible=s->length!=0;
    gboolean changed=!self->preedit_text ||
        strcmp(self->preedit_text->text,s->preedit) || self->preedit_visible!=visible;
    if(changed) {
        g_clear_object(&self->preedit_text);
        self->preedit_text=ibus_text_new_from_string(s->preedit);
        g_object_ref_sink(self->preedit_text);
        if(visible) ibus_text_append_attribute(self->preedit_text,IBUS_ATTR_TYPE_UNDERLINE,
                                               IBUS_ATTR_UNDERLINE_SINGLE,0,-1);
    }
    /* IBus commits to the old input context on focus loss; never to a new field. */
    if(force || changed || self->preedit_cursor!=s->preedit_cursor)
        ibus_engine_update_preedit_text_with_mode(base,self->preedit_text,
            (guint)s->preedit_cursor,visible,IBUS_ENGINE_PREEDIT_COMMIT);
    self->preedit_cursor=(guint)s->preedit_cursor;self->preedit_visible=visible;
    if(s->mode==SZ_CONVERTED && s->candidates.count) {
        changed=!same_candidates(self->lookup_table,&s->candidates);
        if(changed) {
            g_clear_object(&self->lookup_table);
            self->lookup_table=ibus_lookup_table_new(SHIZC_PAGE_SIZE,(guint)s->selected,TRUE,TRUE);
            g_object_ref_sink(self->lookup_table);
            ibus_lookup_table_set_orientation(self->lookup_table,IBUS_ORIENTATION_VERTICAL);
            for(size_t i=0;i<s->candidates.count;++i)
                ibus_lookup_table_append_candidate(self->lookup_table,
                    ibus_text_new_from_string(s->candidates.items[i].text));
            for(unsigned i=1;i<=SHIZC_PAGE_SIZE;++i) {
                char label[2]={(char)('0'+i),'\0'};
                ibus_lookup_table_append_label(self->lookup_table,ibus_text_new_from_string(label));
            }
        }
        if(force || changed || ibus_lookup_table_get_cursor_pos(self->lookup_table)!=s->selected) {
            ibus_lookup_table_set_cursor_pos(self->lookup_table,(guint)s->selected);
            ibus_engine_update_lookup_table(base,self->lookup_table,TRUE);
        }
    } else if(!self->ui_valid || self->lookup_table) {
        ibus_engine_hide_lookup_table(base);g_clear_object(&self->lookup_table);
    }
    if(s->error[0]) {
        changed=!self->auxiliary_text || strcmp(self->auxiliary_text->text,s->error);
        if(changed) {
            g_clear_object(&self->auxiliary_text);
            self->auxiliary_text=ibus_text_new_from_string(s->error);
            g_object_ref_sink(self->auxiliary_text);
        }
        if(force || changed) ibus_engine_update_auxiliary_text(base,self->auxiliary_text,TRUE);
    } else if(!self->ui_valid || self->auxiliary_text) {
        ibus_engine_hide_auxiliary_text(base);g_clear_object(&self->auxiliary_text);
    }
    self->ui_valid=TRUE;
    update_mode(self);
}
static gboolean accepting_input(const ShizcIBus *self) {
    /* A queued event after FocusOut/Disable belongs to the previous field.
     * Do not let it rebuild composition for the next focused client. */
    return self->focused && !self->disabled && !self->sensitive;
}
static void toggle(ShizcIBus *self) {
    if(!accepting_input(self)) return;
    if(self->session->length && shizc_session_commit(self->session)<0) {update(self);return;}
    self->shift_keys=0;self->shift_tap=FALSE;
    self->japanese=!self->japanese;
    update(self);
}
static enum shizc_key key_for(guint keyval) {
    switch(keyval) {
        case IBUS_KEY_space: case IBUS_KEY_KP_Space: return SZ_KEY_SPACE;
        case IBUS_KEY_Henkan: return SZ_KEY_TAB; /* Convert only, never insert space. */
        case IBUS_KEY_Return: case IBUS_KEY_KP_Enter: case IBUS_KEY_ISO_Enter: return SZ_KEY_ENTER;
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
        case IBUS_KEY_Tab: case IBUS_KEY_KP_Tab: case IBUS_KEY_ISO_Left_Tab: return SZ_KEY_TAB;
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
    unsigned mods=0;
    if((state&IBUS_SHIFT_MASK) || keyval==IBUS_KEY_ISO_Left_Tab) mods|=SZ_MOD_SHIFT;
    if(state&IBUS_CONTROL_MASK) mods|=SZ_MOD_CTRL;
    if(state&IBUS_MOD1_MASK) mods|=SZ_MOD_ALT;
    if(state&(IBUS_SUPER_MASK|IBUS_HYPER_MASK|IBUS_META_MASK|IBUS_MOD4_MASK)) mods|=SZ_MOD_SUPER;
    if(state&IBUS_LOCK_MASK) mods|=SZ_MOD_CAPS;
    if(!accepting_input(self)) return FALSE;
    /* A bare Shift is a tap on release. Releasing Shift after typing must not
     * leave temporary ASCII mode while a word such as "Google" is being typed.
     * Track both physical Shift keys and discard stale state after focus loss
     * or a key arriving without Shift. No synchronous I/O occurs here. */
    if(keyval==IBUS_KEY_Shift_L || keyval==IBUS_KEY_Shift_R) {
        guint bit=keyval==IBUS_KEY_Shift_L?1u:2u;
        unsigned shortcut=mods&(SZ_MOD_CTRL|SZ_MOD_ALT|SZ_MOD_SUPER);
        if(state&IBUS_RELEASE_MASK) {
            gboolean tap=(self->shift_keys&bit) && self->shift_tap && !shortcut;
            self->shift_keys&=~bit;
            if(!self->shift_keys) {
                self->shift_tap=FALSE;
                if(tap && self->japanese) {
                    int result=shizc_session_key(self->session,converter,SZ_KEY_SHIFT,0,mods&SZ_MOD_CAPS);
                    if(result) update(self);
                    return result!=0;
                }
            }
        } else {
            if(!self->shift_keys) self->shift_tap=!shortcut;
            else if(shortcut || !(self->shift_keys&bit)) self->shift_tap=FALSE;
            self->shift_keys|=bit;
        }
        return FALSE;
    }
    /* A key pressed before Shift may be released during the tap.
     * Only a press while Shift is down establishes a chord. */
    if(state&IBUS_RELEASE_MASK) return FALSE;
    self->shift_tap=FALSE;
    if(!(state&IBUS_SHIFT_MASK)) self->shift_keys=0;
    unsigned shortcuts=mods&~(unsigned)SZ_MOD_CAPS;
    if(!shortcuts && (keyval==IBUS_KEY_Zenkaku_Hankaku || keyval==IBUS_KEY_Zenkaku ||
                 keyval==IBUS_KEY_Hankaku || keyval==IBUS_KEY_Eisu_toggle)) {toggle(self);return TRUE;}
    if(!shortcuts && (keyval==IBUS_KEY_Hiragana || keyval==IBUS_KEY_Hiragana_Katakana)) {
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
    self->shift_keys=0;self->shift_tap=FALSE;
    shizc_session_reset(self->session);update(self);
}
static void focus_in(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    self->focused=TRUE;
    guint purpose=0,hints=0;
    ibus_engine_get_content_type(base,&purpose,&hints);
    /* PRIVATE disables learning; this engine never learns. PASSWORD/PIN bypass it. */
    gboolean sensitive=purpose==IBUS_INPUT_PURPOSE_PASSWORD || purpose==IBUS_INPUT_PURPOSE_PIN;
    if(sensitive || sensitive!=self->sensitive) shizc_session_reset(self->session);
    self->sensitive=sensitive;self->shift_keys=0;self->shift_tap=FALSE;
    forget_ui(self);
    ibus_engine_register_properties(base,self->properties);
    update(self);
}
static void focus_out(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    self->focused=FALSE;
    /* The COMMIT focus policy above is handled by IBus before this callback. */
    shizc_session_reset(self->session);
    self->shift_keys=0;self->shift_tap=FALSE;
    forget_ui(self);
    ibus_engine_hide_lookup_table(base);
    ibus_engine_hide_auxiliary_text(base);
}
static void enable(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    self->disabled=FALSE;
    if(self->focused) focus_in(base);
}
static void disable(IBusEngine *base) {
    ((ShizcIBus*)base)->disabled=TRUE;
    reset(base);
}
static void content_type(IBusEngine *base,guint purpose,guint hints) {
    (void)hints;
    ShizcIBus *self=(ShizcIBus*)base;
    gboolean sensitive=purpose==IBUS_INPUT_PURPOSE_PASSWORD || purpose==IBUS_INPUT_PURPOSE_PIN;
    if(sensitive!=self->sensitive) {
        self->sensitive=sensitive;
        self->shift_keys=0;self->shift_tap=FALSE;
        shizc_session_reset(self->session);update(self);
    }
}
static void property_activate(IBusEngine *base,const gchar *name,guint state) {
    ShizcIBus *self=(ShizcIBus*)base;
    /* PROP_TYPE_TOGGLE carries a target state. A duplicate notification
     * must not commit the preedit or reverse the previous change. */
    if(!strcmp(name,"InputMode") &&
       (state==PROP_STATE_CHECKED || state==PROP_STATE_UNCHECKED) &&
       self->japanese!=(state==PROP_STATE_CHECKED)) toggle(self);
}
static void page_up(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    if(!accepting_input(self)) return;
    (void)shizc_session_page(self->session,-1);update(self);
}
static void page_down(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    if(!accepting_input(self)) return;
    (void)shizc_session_page(self->session,1);update(self);
}
static void cursor_up(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    if(!accepting_input(self)) return;
    (void)shizc_session_key(self->session,converter,SZ_KEY_UP,0,0);update(self);
}
static void cursor_down(IBusEngine *base) {
    ShizcIBus *self=(ShizcIBus*)base;
    if(!accepting_input(self)) return;
    (void)shizc_session_key(self->session,converter,SZ_KEY_DOWN,0,0);update(self);
}
static void candidate_clicked(IBusEngine *base,guint index,guint button,guint state) {
    (void)state;
    ShizcIBus *self=(ShizcIBus*)base;
    if(!accepting_input(self) || button!=1 || index>=SHIZC_PAGE_SIZE) return;
    size_t absolute=(self->session->selected/SHIZC_PAGE_SIZE)*SHIZC_PAGE_SIZE+index;
    (void)shizc_session_select(self->session,absolute,1);update(self);
}
static void finalize(GObject *object) {
    ShizcIBus *self=(ShizcIBus*)object;
    forget_ui(self);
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
    ibus_property_set_symbol(self->mode_property,ibus_text_new_from_string("あ"));
    ibus_prop_list_append(self->properties,self->mode_property);
}
#ifndef SHIZC_IBUS_NO_MAIN
static void disconnected(GDBusConnection *connection,gboolean remote,GError *error,gpointer data) {
    (void)connection;(void)remote;(void)error;(void)data;ibus_quit();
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
        else if(!strcmp(argv[i],"--version")) {puts("shizc " SHIZC_VERSION);return fflush(stdout)==EOF || ferror(stdout);}
        else if(!strcmp(argv[i],"--help")) {
            puts("ibus-engine-shizc [--ibus] [--dictionary FILE] [--user-dictionary FILE]");return fflush(stdout)==EOF || ferror(stdout);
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
    GError *bus_error=NULL;
    GDBusConnection *connection=shizc_ibus_connect(&bus_error);
    if(!connection) {
        fprintf(stderr,"shizc: %s\n",bus_error?bus_error->message:"IBus connection failed");
        g_clear_error(&bus_error);shizc_engine_close(converter);return 1;
    }
    g_signal_connect(connection,"closed",G_CALLBACK(disconnected),NULL);
    IBusFactory *factory=shizc_ibus_register(connection,by_ibus,shizc_ibus_get_type(),&bus_error);
    if(!factory) {
        fprintf(stderr,"shizc: %s\n",bus_error?bus_error->message:"IBus registration failed");
        g_clear_error(&bus_error);g_dbus_connection_close_sync(connection,NULL,NULL);
        g_object_unref(connection);shizc_engine_close(converter);return 1;
    }
    if(shizc_sandbox_seal(error,sizeof(error))) {
        fprintf(stderr,"shizc: sandbox sealing failed: %s\n",error);
        ibus_object_destroy(IBUS_OBJECT(factory));g_object_unref(factory);
        g_dbus_connection_close_sync(connection,NULL,NULL);g_object_unref(connection);
        shizc_engine_close(converter);return 1;
    }
    ibus_main();
    ibus_object_destroy(IBUS_OBJECT(factory));g_object_unref(factory);
    g_dbus_connection_close_sync(connection,NULL,NULL);g_object_unref(connection);
    shizc_engine_close(converter);
    return 0;
}

#endif /* SHIZC_IBUS_NO_MAIN */
