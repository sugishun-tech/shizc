#ifndef SHIZC_STARTUP_H
#define SHIZC_STARTUP_H
#include <gio/gio.h>
typedef struct _IBusFactory IBusFactory;
/* Only one explicit local Unix endpoint, never fallback/network transports. */
gboolean shizc_ibus_address_is_local(const gchar *address);
/* Caller owns the returned address/connection/factory. Discovery accepts only a
 * bounded regular address file (16 KiB), or IBUS_ADDRESS (4096 bytes). No disk
 * writes, spawning, session-bus lookup, monitoring or reconnection is performed. */
gchar *shizc_ibus_resolve_address(GError **error);
GDBusConnection *shizc_ibus_connect(GError **error);
/* Same bounded authentication/Hello path for an already-open Unix stream. */
GDBusConnection *shizc_ibus_connect_stream(GIOStream *stream, GError **error);
IBusFactory *shizc_ibus_register(GDBusConnection *connection, gboolean by_ibus,
                                 GType engine_type, GError **error);
#endif
