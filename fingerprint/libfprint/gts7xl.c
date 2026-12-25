/*
 * Samsung Galaxy Tab S7+ under-display fingerprint reader (Goodix GW9558 behind
 * Samsung's TrustZone app), through gts7xl-fpbridge.
 *
 * The sensor's data never reaches Linux: Samsung's TA captures, enrolls and
 * matches, so this is a match-in-sensor device. Prints are stored by the TA;
 * the FpPrint only carries the TA's finger id. The bridge runs Samsung's HAL,
 * lights the sensor area and forwards touches; see gts7xl-fpbridge.
 *
 * The device appears when FP_GTS7XL_BRIDGE names the bridge's socket in the
 * environment of the process using libfprint (fprintd), like the virtual drivers.
 *
 * Copyright (C) 2026 The gts7xl-mainline contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#define FP_COMPONENT "gts7xl"

#include "drivers_api.h"
#include <gio/gunixsocketaddress.h>

#define ENROLL_STAGES 10

struct _FpiDeviceGts7xl
{
  FpDevice           parent;
  GSocketConnection *conn;
  GDataInputStream  *in;
  GCancellable      *cancel;
  guint              stage;
};

G_DECLARE_FINAL_TYPE (FpiDeviceGts7xl, fpi_device_gts7xl, FPI, DEVICE_GTS7XL, FpDevice)
G_DEFINE_TYPE (FpiDeviceGts7xl, fpi_device_gts7xl, FP_TYPE_DEVICE)

static const FpIdEntry id_table[] = {
  { .virtual_envvar = "FP_GTS7XL_BRIDGE" },
  { .virtual_envvar = NULL },
};

static void read_reply (FpiDeviceGts7xl *self);

static gboolean
send_line (FpiDeviceGts7xl *self, const char *line, GError **error)
{
  g_autofree char *msg = g_strdup_printf ("%s\n", line);
  GOutputStream *out = g_io_stream_get_output_stream (G_IO_STREAM (self->conn));

  return g_output_stream_write_all (out, msg, strlen (msg), NULL, NULL, error);
}

static FpPrint *
new_print (FpDevice *dev, guint fid)
{
  FpPrint *print = fp_print_new (dev);

  fpi_print_set_type (print, FPI_PRINT_RAW);
  fpi_print_set_device_stored (print, TRUE);
  g_object_set (print, "fpi-data", g_variant_new_uint32 (fid), NULL);
  return print;
}

static guint
print_fid (FpPrint *print)
{
  g_autoptr(GVariant) data = NULL;

  g_object_get (print, "fpi-data", &data, NULL);
  return data && g_variant_is_of_type (data, G_VARIANT_TYPE_UINT32) ? g_variant_get_uint32 (data) : 0;
}

static void
fail_current (FpDevice *dev, GError *error)
{
  switch (fpi_device_get_current_action (dev))
    {
    case FPI_DEVICE_ACTION_ENROLL:
      fpi_device_enroll_complete (dev, NULL, error);
      break;

    case FPI_DEVICE_ACTION_VERIFY:
      fpi_device_verify_complete (dev, error);
      break;

    case FPI_DEVICE_ACTION_IDENTIFY:
      fpi_device_identify_complete (dev, error);
      break;

    case FPI_DEVICE_ACTION_LIST:
      fpi_device_list_complete (dev, NULL, error);
      break;

    case FPI_DEVICE_ACTION_DELETE:
      fpi_device_delete_complete (dev, error);
      break;

    default:
      g_error_free (error);
    }
}

/* One reply line for the running action. Returns TRUE when the action is done. */
static gboolean
handle_line (FpiDeviceGts7xl *self, const char *line)
{
  FpDevice *dev = FP_DEVICE (self);
  FpiDeviceAction action = fpi_device_get_current_action (dev);
  g_auto(GStrv) w = g_strsplit (line, " ", -1);

  fp_dbg ("bridge: %s", line);
  if (!w[0])
    return FALSE;

  if (g_str_equal (w[0], "ERROR"))
    {
      fail_current (dev, fpi_device_error_new_msg (FP_DEVICE_ERROR_GENERAL, "fpbridge: %s", line));
      return TRUE;
    }

  if (g_str_equal (w[0], "FINGER"))
    {
      fpi_device_report_finger_status_changes (dev,
                                               g_strcmp0 (w[1], "DOWN") == 0 ? FP_FINGER_STATUS_PRESENT : FP_FINGER_STATUS_NONE,
                                               g_strcmp0 (w[1], "DOWN") == 0 ? FP_FINGER_STATUS_NONE : FP_FINGER_STATUS_PRESENT);
      return FALSE;
    }

  switch (action)
    {
    case FPI_DEVICE_ACTION_ENROLL:
      if (g_str_equal (w[0], "PROGRESS") && w[1])
        {
          guint stage = MIN (atoi (w[1]) * ENROLL_STAGES / 100, ENROLL_STAGES - 1);

          while (self->stage < stage)
            fpi_device_enroll_progress (dev, ++self->stage, NULL, NULL);
        }
      else if (g_str_equal (w[0], "RETRY"))
        {
          fpi_device_enroll_progress (dev, self->stage, NULL,
                                      fpi_device_retry_new (FP_DEVICE_RETRY_CENTER_FINGER));
        }
      else if (g_str_equal (w[0], "ENROLLED") && w[1])
        {
          FpPrint *print = NULL;

          fpi_device_get_enroll_data (dev, &print);
          fpi_print_set_type (print, FPI_PRINT_RAW);
          fpi_print_set_device_stored (print, TRUE);
          g_object_set (print, "fpi-data", g_variant_new_uint32 (atoi (w[1])), NULL);
          fpi_device_enroll_complete (dev, g_object_ref (print), NULL);
          return TRUE;
        }
      return FALSE;

    case FPI_DEVICE_ACTION_VERIFY:
      if (g_str_equal (w[0], "MATCH") || g_str_equal (w[0], "NOMATCH"))
        {
          FpPrint *print = NULL;
          guint fid = w[1] ? atoi (w[1]) : 0;

          fpi_device_get_verify_data (dev, &print);
          fpi_device_verify_report (dev, fid && fid == print_fid (print) ? FPI_MATCH_SUCCESS : FPI_MATCH_FAIL,
                                    fid ? new_print (dev, fid) : NULL, NULL);
          fpi_device_verify_complete (dev, NULL);
          return TRUE;
        }
      return FALSE;

    case FPI_DEVICE_ACTION_IDENTIFY:
      if (g_str_equal (w[0], "MATCH") || g_str_equal (w[0], "NOMATCH"))
        {
          GPtrArray *prints = NULL;
          FpPrint *match = NULL;
          guint fid = w[1] ? atoi (w[1]) : 0;

          fpi_device_get_identify_data (dev, &prints);
          for (guint i = 0; fid && i < prints->len; i++)
            if (print_fid (g_ptr_array_index (prints, i)) == fid)
              match = g_ptr_array_index (prints, i);
          fpi_device_identify_report (dev, match, fid ? new_print (dev, fid) : NULL, NULL);
          fpi_device_identify_complete (dev, NULL);
          return TRUE;
        }
      return FALSE;

    case FPI_DEVICE_ACTION_LIST:
      if (g_str_equal (w[0], "LIST"))
        {
          GPtrArray *prints = g_ptr_array_new_with_free_func (g_object_unref);

          for (guint i = 1; w[i]; i++)
            if (atoi (w[i]))
              g_ptr_array_add (prints, new_print (dev, atoi (w[i])));
          fpi_device_list_complete (dev, prints, NULL);
          return TRUE;
        }
      return FALSE;

    case FPI_DEVICE_ACTION_DELETE:
      if (g_str_equal (w[0], "DELETED"))
        {
          fpi_device_delete_complete (dev, NULL);
          return TRUE;
        }
      return FALSE;

    default:
      return FALSE;
    }
}

static void
line_ready (GObject *src, GAsyncResult *res, gpointer data)
{
  FpiDeviceGts7xl *self = data;
  g_autoptr(GError) error = NULL;
  g_autofree char *line = g_data_input_stream_read_line_finish_utf8 (G_DATA_INPUT_STREAM (src), res, NULL, &error);

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (!line)
    {
      fail_current (FP_DEVICE (self), error ? g_steal_pointer (&error) :
                    fpi_device_error_new_msg (FP_DEVICE_ERROR_PROTO, "fpbridge closed the connection"));
      return;
    }
  if (!handle_line (self, line))
    read_reply (self);
}

static void
read_reply (FpiDeviceGts7xl *self)
{
  g_data_input_stream_read_line_async (self->in, G_PRIORITY_DEFAULT, self->cancel, line_ready, self);
}

static void
start (FpDevice *dev, const char *cmd)
{
  FpiDeviceGts7xl *self = FPI_DEVICE_GTS7XL (dev);
  GError *error = NULL;

  self->stage = 0;
  if (!send_line (self, cmd, &error))
    {
      fail_current (dev, error);
      return;
    }
  if (fpi_device_get_current_action (dev) == FPI_DEVICE_ACTION_VERIFY ||
      fpi_device_get_current_action (dev) == FPI_DEVICE_ACTION_IDENTIFY ||
      fpi_device_get_current_action (dev) == FPI_DEVICE_ACTION_ENROLL)
    fpi_device_report_finger_status (dev, FP_FINGER_STATUS_NEEDED);
  read_reply (self);
}

static void
dev_open (FpDevice *dev)
{
  FpiDeviceGts7xl *self = FPI_DEVICE_GTS7XL (dev);
  g_autoptr(GSocketClient) client = g_socket_client_new ();
  g_autoptr(GSocketAddress) addr = NULL;
  const char *path = g_getenv ("FP_GTS7XL_BRIDGE");
  GError *error = NULL;

  addr = g_unix_socket_address_new (path && *path ? path : "/run/gts7xl-fp/bridge.sock");
  self->conn = g_socket_client_connect (client, G_SOCKET_CONNECTABLE (addr), NULL, &error);
  if (self->conn)
    {
      self->in = g_data_input_stream_new (g_io_stream_get_input_stream (G_IO_STREAM (self->conn)));
      self->cancel = g_cancellable_new ();
    }
  fpi_device_open_complete (dev, error);
}

static void
dev_close (FpDevice *dev)
{
  FpiDeviceGts7xl *self = FPI_DEVICE_GTS7XL (dev);

  g_cancellable_cancel (self->cancel);
  g_clear_object (&self->cancel);
  g_clear_object (&self->in);
  if (self->conn)
    g_io_stream_close (G_IO_STREAM (self->conn), NULL, NULL);
  g_clear_object (&self->conn);
  fpi_device_close_complete (dev, NULL);
}

static void
dev_probe (FpDevice *dev)
{
  fpi_device_set_nr_enroll_stages (dev, ENROLL_STAGES);
  fpi_device_probe_complete (dev, "gts7xl-0", NULL, NULL);
}

static void
dev_enroll (FpDevice *dev)
{
  start (dev, "ENROLL");
}

static void
dev_verify (FpDevice *dev)
{
  start (dev, "VERIFY");
}

static void
dev_identify (FpDevice *dev)
{
  start (dev, "VERIFY");
}

static void
dev_list (FpDevice *dev)
{
  start (dev, "LIST");
}

static void
dev_delete (FpDevice *dev)
{
  g_autofree char *cmd = NULL;
  FpPrint *print = NULL;

  fpi_device_get_delete_data (dev, &print);
  cmd = g_strdup_printf ("DELETE %u", print_fid (print));
  start (dev, cmd);
}

static void
dev_cancel (FpDevice *dev)
{
  FpiDeviceGts7xl *self = FPI_DEVICE_GTS7XL (dev);

  /* The bridge answers OK; the pending read then reports the cancellation */
  g_cancellable_cancel (self->cancel);
  g_clear_object (&self->cancel);
  self->cancel = g_cancellable_new ();
  send_line (self, "CANCEL", NULL);
  fail_current (dev, g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled"));
}

static void
fpi_device_gts7xl_init (FpiDeviceGts7xl *self)
{
}

static void
fpi_device_gts7xl_class_init (FpiDeviceGts7xlClass *klass)
{
  FpDeviceClass *dev_class = FP_DEVICE_CLASS (klass);

  dev_class->id = FP_COMPONENT;
  dev_class->full_name = "Samsung Galaxy Tab S7+ under-display sensor";
  dev_class->type = FP_DEVICE_TYPE_VIRTUAL;
  dev_class->id_table = id_table;
  dev_class->scan_type = FP_SCAN_TYPE_PRESS;
  dev_class->nr_enroll_stages = ENROLL_STAGES;

  dev_class->probe = dev_probe;
  dev_class->open = dev_open;
  dev_class->close = dev_close;
  dev_class->enroll = dev_enroll;
  dev_class->verify = dev_verify;
  dev_class->identify = dev_identify;
  dev_class->list = dev_list;
  dev_class->delete = dev_delete;
  dev_class->cancel = dev_cancel;

  fpi_device_class_auto_initialize_features (dev_class);
}
