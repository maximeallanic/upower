/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#ifndef __UP_PEN_BATTERY_H
#define __UP_PEN_BATTERY_H

#include <glib.h>
#include <gudev/gudev.h>

#include "up-device.h"

G_BEGIN_DECLS

gboolean	 up_pen_battery_native_is_charger	(GUdevDevice *native);
gboolean	 up_pen_battery_input_is_internal_pen	(GUdevDevice *input);

void		 up_pen_battery_add_charger		(UpDevice *charger);
void		 up_pen_battery_add_pen			(UpDevice *pen);
gboolean	 up_pen_battery_is_pen			(UpDevice *pen);

void		 up_pen_battery_charger_refreshed	(UpDevice *charger,
							 UpRefreshReason reason);
void		 up_pen_battery_refresh			(UpDevice *pen,
							 UpRefreshReason reason,
							 gboolean present,
							 UpDeviceState state,
							 gdouble percentage);

G_END_DECLS

#endif /* __UP_PEN_BATTERY_H */
