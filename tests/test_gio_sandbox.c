/* SPDX-License-Identifier: BSD-3-Clause
 * Authenticate real GDBus peers over a local socketpair, then exchange a signal
 * with worker threads and the main loop subject to the sealed syscall filter.
 */
#define _GNU_SOURCE
#include "shizc.h"
#include <gio/gio.h>
#include <sys/socket.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
static int pairfd[2];
static GDBusConnection *client;
static GMainLoop *loop;
static int received;
static void signal_received(GDBusConnection *c,const gchar *sender,
 const gchar *path,const gchar *interface,const gchar *signal,
 GVariant *parameters,gpointer unused) {
 (void)c;(void)sender;(void)path;(void)interface;(void)signal;(void)unused;
 const gchar *value=NULL;g_variant_get(parameters,"(&s)",&value);
 received=g_strcmp0(value,"local")==0;
 g_main_loop_quit(loop);
}
static gboolean timeout_signal(gpointer unused) {
 (void)unused;g_main_loop_quit(loop);return G_SOURCE_REMOVE;
}
static gpointer client_fn(gpointer unused) {
 (void)unused;
 GError*e=NULL;GSocket*s=g_socket_new_from_fd(pairfd[1],&e);
 if(!s){fprintf(stderr,"client socket: %s\n",e->message);return NULL;}
 GSocketConnection*c=g_socket_connection_factory_create_connection(s);
 client=g_dbus_connection_new_sync(G_IO_STREAM(c),NULL,G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT,NULL,NULL,&e);
 if(!client)fprintf(stderr,"client DBus: %s\n",e->message);
 g_object_unref(c);g_object_unref(s);return NULL;
}
int main(void) {
 alarm(90); /* Bound initial authentication as well as later IPC. */
 if(socketpair(AF_UNIX,SOCK_STREAM,0,pairfd)){perror("pair");return 1;}
 char err[256];if(shizc_sandbox_enter(0,err,sizeof(err))){fprintf(stderr,"enter: %s\n",err);return 1;}
 /* IBusBus initializes its existing address directory using this GLib helper.
  * mkdir itself stays blocked; GLib's read-only fallback must recognize the
  * existing directory instead of failing because the initial mkdir got EPERM.
  */
 if(g_mkdir_with_parents("/tmp",0700)!=0){perror("existing directory check");return 1;}
 GError*e=NULL;GSocket*s=g_socket_new_from_fd(pairfd[0],&e);
 if(!s){fprintf(stderr,"server socket: %s\n",e->message);return 1;}
 GSocketConnection*c=g_socket_connection_factory_create_connection(s);
 gchar*guid=g_dbus_generate_guid();GThread*t=g_thread_new("dbus-test",client_fn,NULL);
 GDBusConnection*server=g_dbus_connection_new_sync(G_IO_STREAM(c),guid,G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_SERVER,NULL,NULL,&e);
 if(!server){fprintf(stderr,"server DBus: %s\n",e->message);return 1;}
 g_thread_join(t);g_free(guid);if(!client)return 1;
 loop=g_main_loop_new(NULL,FALSE);
 guint subscription=g_dbus_connection_signal_subscribe(server,NULL,"org.test.Signal","Ping","/test",NULL,G_DBUS_SIGNAL_FLAGS_NONE,signal_received,NULL,NULL);
 if(shizc_sandbox_seal(err,sizeof(err))){fprintf(stderr,"seal: %s\n",err);return 1;}
 if(!g_dbus_connection_emit_signal(client,NULL,"/test","org.test.Signal","Ping",g_variant_new("(s)","local"),&e)){fprintf(stderr,"emit: %s\n",e->message);return 1;}
 if(!g_dbus_connection_flush_sync(client,NULL,&e)){fprintf(stderr,"flush: %s\n",e->message);return 1;}
 guint timer=g_timeout_add_seconds(5,timeout_signal,NULL);
 g_main_loop_run(loop);
 if(!received){fputs("server did not receive local signal\n",stderr);return 1;}
 g_source_remove(timer);g_dbus_connection_signal_unsubscribe(server,subscription);
 g_main_loop_unref(loop);
 if(!g_dbus_connection_close_sync(client,NULL,&e)){fprintf(stderr,"close: %s\n",e->message);return 1;}
 g_object_unref(client);g_object_unref(server);g_object_unref(c);g_object_unref(s);
 puts("GLib/GIO authenticated local D-Bus send/receive/flush/close succeeded under sealed sandbox.");return 0;
}
