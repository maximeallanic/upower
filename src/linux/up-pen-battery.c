/* -*- Mode: C; tab-width: 8; indent-tabs-mode: t; c-basic-offset: 8 -*-
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

/*
 * One pen, several batteries.
 *
 * A pen that docks into the machine is reported by two kernel power supplies
 * that know nothing of each other:
 *
 *  - the digitizer's HID battery (scope Device, parent: the internal touch
 *    controller). It is present only after the pen touched the screen, and
 *    reports the level of a pen in use;
 *  - the pen charger of the embedded controller (scope Device, tagged
 *    UPOWER_PEN_CHARGER by a udev rule). It reports the level and the
 *    charging state of a pen sitting on the charger, and nothing otherwise.
 *
 * They are one device for the user. The pen is the HID battery of an internal
 * pen digitizer (a sibling input node with ID_INPUT_TABLET and
 * ID_INTEGRATION=internal); the chargers are folded into it and never shown
 * on their own. Each source remembers when it last brought news (its values
 * changed, or the kernel sent an event for it), and the pen shows the source
 * with the most recent news. A charger that keeps saying "charging" after the
 * pen was taken away is no news, so it loses to the digitizer's first report;
 * a source that is unknown or absent never wins, and when no source is valid
 * the pen is hidden rather than shown at 0 %. Sources that have not changed
 * since the daemon started tie, and a valid charger wins the tie: the digitizer
 * only has the last report it made, the charger is asked to the controller
 * each time and is current.
 */

#include "config.h"

#include <glib.h>
#include <glib-object.h>
#include <gudev/gudev.h>

#include "up-device-supply.h"
#include "up-pen-battery.h"

#define PEN_CHARGER_PROPERTY	"UPOWER_PEN_CHARGER"
#define READING_KEY		"up-pen-battery-reading"
#define PEN_KEY			"up-pen-battery-pen"

typedef struct {
	gboolean	 valid;
	UpDeviceState	 state;
	gdouble		 percentage;
	gint64		 news;		/* monotonic time of the last news */
} PenReading;

/* Not owning: each entry removes itself when its device is finalized */
static GPtrArray *chargers = NULL;
static GPtrArray *pens = NULL;

static void
registry_forget (gpointer data, GObject *where_the_object_was)
{
	GPtrArray *array = data;

	g_ptr_array_remove_fast (array, where_the_object_was);
}

static void
registry_add (GPtrArray **array, UpDevice *device)
{
	if (*array == NULL)
		*array = g_ptr_array_new ();
	if (g_ptr_array_find (*array, device, NULL))
		return;
	g_ptr_array_add (*array, device);
	g_object_weak_ref (G_OBJECT (device), registry_forget, *array);
}

gboolean
up_pen_battery_native_is_charger (GUdevDevice *native)
{
	const gchar *scope;

	scope = g_udev_device_get_sysfs_attr (native, "scope");
	return g_udev_device_get_property_as_boolean (native, PEN_CHARGER_PROPERTY) &&
	       scope != NULL && g_ascii_strcasecmp (scope, "device") == 0;
}

gboolean
up_pen_battery_input_is_internal_pen (GUdevDevice *input)
{
	return g_udev_device_get_property_as_boolean (input, "ID_INPUT_TABLET") &&
	       g_strcmp0 (g_udev_device_get_property (input, "ID_INTEGRATION"), "internal") == 0;
}

void
up_pen_battery_add_charger (UpDevice *charger)
{
	registry_add (&chargers, charger);
}

gboolean
up_pen_battery_is_pen (UpDevice *pen)
{
	return g_object_get_data (G_OBJECT (pen), PEN_KEY) != NULL;
}

void
up_pen_battery_add_pen (UpDevice *pen)
{
	if (up_pen_battery_is_pen (pen))
		return;
	g_object_set_data (G_OBJECT (pen), PEN_KEY, GINT_TO_POINTER (1));
	registry_add (&pens, pen);
	/* Not news: the pen was only recognised; show what the sources say now */
	up_device_refresh_internal (pen, UP_REFRESH_INIT);
}

/* Records what a source says and when it last brought news */
static PenReading *
observe (GObject *source, gboolean valid, UpDeviceState state, gdouble percentage, gboolean event)
{
	PenReading *reading = g_object_get_data (source, READING_KEY);
	gboolean changed;

	if (reading == NULL) {
		reading = g_new0 (PenReading, 1);
		g_object_set_data_full (source, READING_KEY, reading, g_free);
		/* First sight: the values are not news, there is nothing to compare
		 * them with. Sources seen first at start-up tie (a valid charger
		 * wins, see up_pen_battery_refresh). */
		changed = FALSE;
	} else {
		changed = reading->valid != valid ||
			  reading->state != state ||
			  reading->percentage != percentage;
	}

	reading->valid = valid;
	reading->state = state;
	reading->percentage = percentage;
	if (changed || event)
		reading->news = g_get_monotonic_time ();

	return reading;
}

static PenReading *
observe_charger (UpDevice *charger, gboolean event)
{
	GUdevDevice *native = G_UDEV_DEVICE (up_device_get_native (charger));
	UpDeviceState state = up_device_supply_get_state (native);
	gdouble percentage = g_udev_device_get_sysfs_attr_as_double_uncached (native, "capacity");

	/* A charger that does not know its pen reports an unknown status */
	return observe (G_OBJECT (charger), state != UP_DEVICE_STATE_UNKNOWN, state, percentage, event);
}

void
up_pen_battery_charger_refreshed (UpDevice *charger, UpRefreshReason reason)
{
	guint i;

	observe_charger (charger, reason == UP_REFRESH_EVENT);

	for (i = 0; pens != NULL && i < pens->len; i++)
		up_device_refresh_internal (g_ptr_array_index (pens, i), UP_REFRESH_PEN_CHARGER);
}

/* Showing or hiding the pen is the backend's job, on a change of this property */
static void
set_disconnected (UpDevice *pen, gboolean disconnected)
{
	gboolean current;

	g_object_get (pen, "disconnected", &current, NULL);
	if (current != disconnected)
		g_object_set (pen, "disconnected", disconnected, NULL);
}

void
up_pen_battery_refresh (UpDevice *pen,
			UpRefreshReason reason,
			gboolean present,
			UpDeviceState state,
			gdouble percentage)
{
	/* A report from the digitizer is news about the pen; a poll or a
	 * charger's event is not */
	PenReading *best = observe (G_OBJECT (pen), present, state, percentage,
				    reason == UP_REFRESH_EVENT);
	guint i;

	for (i = 0; chargers != NULL && i < chargers->len; i++) {
		PenReading *reading = observe_charger (g_ptr_array_index (chargers, i), FALSE);

		if (reading->valid && (!best->valid || reading->news >= best->news))
			best = reading;
	}

	if (!best->valid) {
		g_object_set (pen,
			      "is-present", FALSE,
			      "percentage", 0.0,
			      "state", UP_DEVICE_STATE_UNKNOWN,
			      NULL);
		set_disconnected (pen, TRUE);
		return;
	}

	g_object_set (pen,
		      "is-present", TRUE,
		      "percentage", best->percentage,
		      /* Same rule as every device battery: full is full */
		      "state", best->percentage == 100.0 ? UP_DEVICE_STATE_FULLY_CHARGED : best->state,
		      NULL);
	set_disconnected (pen, FALSE);
}
