#include "PortalNameHold.h"

#undef signals
#include <gio/gio.h>

#include <cstring>
#include <map>
#include <mutex>
#include <vector>

namespace {
constexpr guint32 kDoNotQueue = 0x4;
constexpr guint32 kPrimaryOwner = 1;
} // namespace

struct PortalNameHold::State {
    GDBusConnection *bus = nullptr;
    QByteArray name;
    std::mutex mutex;
    QByteArray successor;
    // Calls kept until there is somebody to pass them to.
    std::vector<GDBusMessage *> kept;
    // Serial of a call passed on -> the call it answers.
    std::map<guint32, GDBusMessage *> passed;
};

PortalNameHold::Result PortalNameHold::take(const char *name, PortalNameHold **hold)
{
    *hold = nullptr;
    gchar *address = g_dbus_address_get_for_bus_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!address)
        return Result::NoBus;
    GDBusConnection *bus = g_dbus_connection_new_for_address_sync(
        address,
        GDBusConnectionFlags(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT
                             | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
        nullptr, nullptr, nullptr);
    g_free(address);
    if (!bus)
        return Result::NoBus;
    g_dbus_connection_set_exit_on_close(bus, FALSE);

    auto *self = new PortalNameHold;
    self->d = new State;
    self->d->bus = bus;
    self->d->name = name;
    // Before the name: the call that started us follows it at once.
    g_dbus_connection_add_filter(bus, &PortalNameHold::filter, self, nullptr);

    GVariant *reply = g_dbus_connection_call_sync(
        bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "RequestName", g_variant_new("(su)", name, kDoNotQueue), G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr);
    guint32 result = 0;
    if (reply) {
        g_variant_get(reply, "(u)", &result);
        g_variant_unref(reply);
    }
    if (result == kPrimaryOwner) {
        *hold = self;
        return Result::Held;
    }
    // The connection, its filter and `self` are left as they are: the
    // process is about to end, or to go on without them.
    g_dbus_connection_close(bus, nullptr, nullptr, nullptr);
    return reply ? Result::Taken : Result::NoBus;
}

// Runs on GDBus's own thread, so nothing here waits for the application.
GDBusMessage *PortalNameHold::filter(GDBusConnection *connection, GDBusMessage *message,
                                     int incoming, void *selfPointer)
{
    if (!incoming)
        return message;
    auto *self = static_cast<PortalNameHold *>(selfPointer);
    State *d = self->d;

    switch (g_dbus_message_get_message_type(message)) {
    case G_DBUS_MESSAGE_TYPE_METHOD_CALL: {
        const char *interface = g_dbus_message_get_interface(message);
        const bool ours = interface
                          && (std::strcmp(interface, "org.freedesktop.impl.portal.FileChooser") == 0
                              || std::strcmp(interface, "org.freedesktop.impl.portal.Request") == 0);
        if (ours) {
            std::lock_guard<std::mutex> lock(d->mutex);
            if (d->successor.isEmpty())
                d->kept.push_back(message); // takes the reference we were given
            else {
                self->passOn(message);
                g_object_unref(message);
            }
            return nullptr;
        }
        // Anything else (the portal reading properties of a request, say)
        // is answered now: an answer that waited for the application would
        // be the wait this class exists to remove.
        if (!(g_dbus_message_get_flags(message) & G_DBUS_MESSAGE_FLAGS_NO_REPLY_EXPECTED)) {
            GDBusMessage *error = g_dbus_message_new_method_error_literal(
                message, "org.freedesktop.DBus.Error.UnknownMethod", "The picker is starting");
            g_dbus_connection_send_message(connection, error, G_DBUS_SEND_MESSAGE_FLAGS_NONE,
                                           nullptr, nullptr);
            g_object_unref(error);
        }
        g_object_unref(message);
        return nullptr;
    }
    case G_DBUS_MESSAGE_TYPE_METHOD_RETURN:
    case G_DBUS_MESSAGE_TYPE_ERROR: {
        GDBusMessage *call = nullptr;
        {
            std::lock_guard<std::mutex> lock(d->mutex);
            const auto it = d->passed.find(g_dbus_message_get_reply_serial(message));
            if (it == d->passed.end())
                return message;
            call = it->second;
            d->passed.erase(it);
        }
        // The successor's answer, readdressed to whoever asked.
        if (GDBusMessage *answer = g_dbus_message_copy(message, nullptr)) {
            g_dbus_message_set_destination(answer, g_dbus_message_get_sender(call));
            g_dbus_message_set_reply_serial(answer, g_dbus_message_get_serial(call));
            g_dbus_message_set_sender(answer, nullptr);
            g_dbus_message_set_serial(answer, 0);
            g_dbus_connection_send_message(connection, answer, G_DBUS_SEND_MESSAGE_FLAGS_NONE,
                                           nullptr, nullptr);
            g_object_unref(answer);
        }
        g_object_unref(call);
        g_object_unref(message);
        return nullptr;
    }
    default:
        return message;
    }
}

// With the mutex held and a successor known.
void PortalNameHold::passOn(GDBusMessage *call)
{
    GDBusMessage *copy = g_dbus_message_copy(call, nullptr);
    if (!copy)
        return;
    g_dbus_message_set_destination(copy, d->successor.constData());
    g_dbus_message_set_sender(copy, nullptr);
    g_dbus_message_set_serial(copy, 0);
    volatile guint32 serial = 0;
    if (g_dbus_connection_send_message(d->bus, copy, G_DBUS_SEND_MESSAGE_FLAGS_NONE, &serial,
                                       nullptr)) {
        if (!(g_dbus_message_get_flags(call) & G_DBUS_MESSAGE_FLAGS_NO_REPLY_EXPECTED))
            d->passed[guint32(serial)] = G_DBUS_MESSAGE(g_object_ref(call));
    }
    g_object_unref(copy);
}

void PortalNameHold::handOver(const QByteArray &successor)
{
    {
        std::lock_guard<std::mutex> lock(d->mutex);
        d->successor = successor;
        for (GDBusMessage *call : d->kept) {
            passOn(call);
            g_object_unref(call);
        }
        d->kept.clear();
    }
    // The bus gives the name to the next in its queue, the successor, in the
    // same step: no caller ever finds it unowned. A call that still reaches
    // this connection in between is passed on by the filter.
    GVariant *reply = g_dbus_connection_call_sync(
        d->bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "ReleaseName", g_variant_new("(s)", d->name.constData()), G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, 5000, nullptr, nullptr);
    if (reply)
        g_variant_unref(reply);
}
