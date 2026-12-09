#ifndef SHIZC_IBUS_H
#define SHIZC_IBUS_H
#include "shizc.h"
#include <glib-object.h>
GType shizc_ibus_get_type(void);
/* Converter is immutable after startup, shared only on the GLib main thread. */
void shizc_ibus_use_engine(shizc_engine *engine);
#endif
