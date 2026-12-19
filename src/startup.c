/* SPDX-License-Identifier: BSD-3-Clause */
#define _POSIX_C_SOURCE 200809L
#include "shizc.h"
#include "shizc_startup.h"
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
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define SHIZC_COMPONENT "org.freedesktop.IBus.Shizc"
#define ADDRESS_LIMIT 4096u
#define ADDRESS_FILE_LIMIT 16384u
#ifndef SHIZC_ICON
#define SHIZC_ICON "/usr/share/icons/hicolor/scalable/apps/shizc.svg"
#endif

gboolean shizc_ibus_address_is_local(const gchar *address) {
    if(!address || strnlen(address,ADDRESS_LIMIT+1)>ADDRESS_LIMIT ||
       !g_str_has_prefix(address,"unix:") || strchr(address,';')) return FALSE;
    /* g_dbus_is_supported_address validates escaping and Unix key/value grammar. */
    if(!g_dbus_is_supported_address(address,NULL)) return FALSE;
    gchar **parts=g_strsplit(address+5,",",-1);
    /* GDBus accepts repeated fields and relative paths. Check the actual
     * decoded name before a backend can truncate it to fit sockaddr_un. */
    gboolean valid=TRUE,have_endpoint=FALSE,have_guid=FALSE;
    for(gchar **p=parts;*p && valid;++p) {
        if(g_str_has_prefix(*p,"guid=")) {
            valid=!have_guid && g_dbus_is_guid(*p+5);
            have_guid=TRUE;
            continue;
        }
        gboolean path=g_str_has_prefix(*p,"path=");
        if(have_endpoint || (!path && !g_str_has_prefix(*p,"abstract="))) {
            valid=FALSE;
            break;
        }
        gchar *name=g_uri_unescape_string(*p+(path?5:9),NULL);
        valid=name && *name && (!path || name[0]=='/') &&
              strlen(name)<sizeof(((struct sockaddr_un*)0)->sun_path);
        g_free(name);
        have_endpoint=TRUE;
    }
    g_strfreev(parts);
    return valid && have_endpoint;
}

static gchar *validate_address(const gchar *address,GError **error) {
    if(!shizc_ibus_address_is_local(address)) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_ARGUMENT,
                            "IBus requires one explicit local unix:path or unix:abstract address");
        return NULL;
    }
    return g_strdup(address);
}

gchar *shizc_ibus_resolve_address(GError **error) {
    /* libibus supplies its normal X11/Wayland filename, but its address reader
     * uses blocking fopen(). A FIFO or device there could hang before the
     * connection timeout is installed. Read one bounded regular-file snapshot. */
    const gchar *environment=g_getenv("IBUS_ADDRESS");
    if(environment) {
        if(*environment) return validate_address(environment,error);
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_NOT_FOUND,"IBUS_ADDRESS is empty");
        return NULL;
    }
    const gchar *path=ibus_get_socket_path();
    int fd=path?open(path,O_RDONLY|O_CLOEXEC|O_NONBLOCK):-1;
    if(fd<0) {
        int saved=path?errno:ENOENT;
        g_set_error_literal(error,G_IO_ERROR,g_io_error_from_errno(saved),
            "Cannot read the local IBus address file; select IBus with im-config and log in again");
        return NULL;
    }
    struct stat st;
    if(fstat(fd,&st)) {
        int saved=errno;close(fd);
        g_set_error_literal(error,G_IO_ERROR,g_io_error_from_errno(saved),"Cannot inspect the IBus address file");
        return NULL;
    }
    if(!S_ISREG(st.st_mode) || st.st_size<0 || (uint64_t)st.st_size>ADDRESS_FILE_LIMIT) {
        close(fd);
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,
                            "IBus address must be a regular file of at most 16 KiB");
        return NULL;
    }
    char contents[ADDRESS_FILE_LIMIT+1];size_t used=0;
    while(used<sizeof(contents)) {
        ssize_t n=read(fd,contents+used,sizeof(contents)-used);
        if(n<0 && errno==EINTR) continue;
        if(n<0) {
            int saved=errno;close(fd);
            g_set_error_literal(error,G_IO_ERROR,g_io_error_from_errno(saved),"Cannot read the IBus address file");
            return NULL;
        }
        if(!n) break;
        used+=(size_t)n;
    }
    close(fd);
    if(used>ADDRESS_FILE_LIMIT || memchr(contents,'\0',used)) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Invalid or oversized IBus address file");
        return NULL;
    }
    contents[used]='\0';
    const char *address=NULL;gint64 daemon_pid=0;gboolean have_pid=FALSE;
    for(char *line=contents;line;) {
        char *next=strchr(line,'\n');
        if(next) *next++='\0';
        size_t n=strlen(line);
        if(n && line[n-1]=='\r') line[n-1]='\0';
        if(g_str_has_prefix(line,"IBUS_ADDRESS=")) {
            if(address) goto malformed;
            address=line+sizeof("IBUS_ADDRESS=")-1;
        } else if(g_str_has_prefix(line,"IBUS_DAEMON_PID=")) {
            char *end;const char *value=line+sizeof("IBUS_DAEMON_PID=")-1;
            if(have_pid || !g_ascii_isdigit(*value)) goto malformed;
            errno=0;daemon_pid=g_ascii_strtoll(value,&end,10);
            if(errno || *end || daemon_pid<=0 || daemon_pid>G_MAXINT) goto malformed;
            have_pid=TRUE;
        }
        line=next;
    }
    if(!address || !have_pid) goto malformed;
    if(kill((pid_t)daemon_pid,0)) {
        int saved=errno;
        g_set_error_literal(error,G_IO_ERROR,g_io_error_from_errno(saved==ESRCH?ENOENT:saved),
            "No accessible running IBus daemon matches the address file; restart IBus or log in again");
        return NULL;
    }
    return validate_address(address,error);
malformed:
    g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_DATA,"Invalid IBus address or daemon PID record");
    return NULL;
}

/* Run the asynchronous GDBus constructor in a bounded startup loop. A timeout
 * cancels the same operation; the callback must finish before stack state dies.
 * This covers transport connection, EXTERNAL authentication, and bus Hello. */
typedef struct {
    GMainLoop *loop;
    GCancellable *cancel;
    GDBusConnection *connection;
    GError *error;
    gboolean address_based,expired,done;
} ConnectionAttempt;
static gboolean connection_timeout(gpointer data) {
    ConnectionAttempt *attempt=data;
    attempt->expired=TRUE;
    g_cancellable_cancel(attempt->cancel);
    return G_SOURCE_REMOVE;
}
static void connection_complete(GObject *source,GAsyncResult *result,gpointer data) {
    (void)source;ConnectionAttempt *attempt=data;
    attempt->connection=attempt->address_based
        ?g_dbus_connection_new_for_address_finish(result,&attempt->error)
        :g_dbus_connection_new_finish(result,&attempt->error);
    attempt->done=TRUE;g_main_loop_quit(attempt->loop);
}
static GDBusConnection *connect_wait(const gchar *address,GIOStream *stream,GError **error) {
    ConnectionAttempt attempt={0};
    attempt.address_based=address!=NULL;
    GMainContext *context=g_main_context_ref_thread_default();
    attempt.loop=g_main_loop_new(context,FALSE);attempt.cancel=g_cancellable_new();
    GSource *timer=g_timeout_source_new(5000);
    g_source_set_callback(timer,connection_timeout,&attempt,NULL);
    g_source_attach(timer,context);
    GDBusConnectionFlags flags=G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                               G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION;
    if(address)
        g_dbus_connection_new_for_address(address,flags,NULL,attempt.cancel,connection_complete,&attempt);
    else
        g_dbus_connection_new(stream,NULL,flags,NULL,attempt.cancel,connection_complete,&attempt);
    if(!attempt.done)g_main_loop_run(attempt.loop);
    g_source_destroy(timer);g_source_unref(timer);
    g_main_loop_unref(attempt.loop);g_main_context_unref(context);g_object_unref(attempt.cancel);
    if(attempt.expired) {
        g_clear_object(&attempt.connection);g_clear_error(&attempt.error);
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_TIMED_OUT,
                            "Local IBus connection/authentication timed out after 5 seconds");
        return NULL;
    }
    if(!attempt.connection) {
        if(attempt.error) {
            g_prefix_error(&attempt.error,"Cannot connect to the local IBus daemon: ");
            g_propagate_error(error,attempt.error);
        } else g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"Local IBus connection failed");
        return NULL;
    }
    if(g_dbus_connection_is_closed(attempt.connection)) {
        g_object_unref(attempt.connection);
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_CLOSED,"Local IBus closed during startup");
        return NULL;
    }
    g_dbus_connection_set_exit_on_close(attempt.connection,FALSE);
    return attempt.connection;
}
GDBusConnection *shizc_ibus_connect(GError **error) {
    gchar *address=shizc_ibus_resolve_address(error);
    if(!address)return NULL;
    GDBusConnection *connection=connect_wait(address,NULL,error);
    g_free(address);return connection;
}
GDBusConnection *shizc_ibus_connect_stream(GIOStream *stream,GError **error) {
    /* The production process connects by address. The shared wait/authentication
     * path is also usable with an already-open Unix stream, without new sockets. */
    if(!G_IS_SOCKET_CONNECTION(stream) ||
       g_socket_get_family(g_socket_connection_get_socket(G_SOCKET_CONNECTION(stream)))!=G_SOCKET_FAMILY_UNIX) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_ARGUMENT,
                            "IBus requires a connected local Unix stream");
        return NULL;
    }
    return connect_wait(NULL,stream,error);
}

IBusFactory *shizc_ibus_register(GDBusConnection *connection,gboolean by_ibus,
                                 GType engine_type,GError **error) {
    if(!G_IS_DBUS_CONNECTION(connection) || g_dbus_connection_is_closed(connection) ||
       !g_type_is_a(engine_type,IBUS_TYPE_ENGINE)) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_ARGUMENT,
                            "Cannot register shizc on an invalid or closed IBus connection");
        return NULL;
    }
    IBusFactory *factory=ibus_factory_new(connection);
    if(!factory) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"Cannot create the IBus factory");
        return NULL;
    }
    if(g_object_is_floating(factory)) g_object_ref_sink(factory);
    ibus_factory_add_engine(factory,"shizc",engine_type);
    GVariant *reply=NULL;
    if(by_ibus) {
        reply=g_dbus_connection_call_sync(connection,"org.freedesktop.DBus",
            "/org/freedesktop/DBus","org.freedesktop.DBus","RequestName",
            g_variant_new("(su)",SHIZC_COMPONENT,IBUS_BUS_NAME_FLAG_DO_NOT_QUEUE),
            G_VARIANT_TYPE("(u)"),G_DBUS_CALL_FLAGS_NONE,5000,NULL,error);
        if(reply) {
            guint32 owner=0;g_variant_get(reply,"(u)",&owner);g_variant_unref(reply);reply=NULL;
            if(owner==IBUS_BUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) return factory;
            g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_EXISTS,
                "Another shizc engine already owns the IBus service name; restart IBus to load this version");
        } else if(error && *error) g_prefix_error(error,"IBus RequestName failed: ");
    } else {
        IBusComponent *component=ibus_component_new(SHIZC_COMPONENT,"shizc Japanese input",
            SHIZC_VERSION,"BSD-3-Clause","shizc contributors","","","");
        IBusEngineDesc *desc=ibus_engine_desc_new("shizc","shizc","Offline Japanese input",
            "ja","BSD-3-Clause","shizc contributors",SHIZC_ICON,"default");
        ibus_component_add_engine(component,desc);
        GVariant *serialized=ibus_serializable_serialize(IBUS_SERIALIZABLE(component));
        reply=g_dbus_connection_call_sync(connection,"org.freedesktop.IBus",
            "/org/freedesktop/IBus","org.freedesktop.IBus","RegisterComponent",
            g_variant_new("(v)",serialized),G_VARIANT_TYPE("()"),
            G_DBUS_CALL_FLAGS_NONE,5000,NULL,error);
        g_object_unref(component);
        if(reply) {g_variant_unref(reply);return factory;}
        if(error && *error) g_prefix_error(error,"IBus RegisterComponent failed: ");
    }
    ibus_object_destroy(IBUS_OBJECT(factory));g_object_unref(factory);return NULL;
}
