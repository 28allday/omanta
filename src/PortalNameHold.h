// Holds the picker's bus name from the first moment of the process.
//
// xdg-desktop-portal waits for the picker's name before it does anything
// else, and the desktop's Qt theme asks the portal for its settings with a
// blocking call inside QGuiApplication's constructor, long before QtDBus
// could register that name: each waits for the other until D-Bus gives up
// 25 s later, and the dialog the user asked for is that late.
//
// So the name is taken first, on a connection of its own, before there is
// an application object. Calls that arrive on it are kept; once the real
// connection is ready and queued for the name, handOver() releases it and
// passes the kept calls on, and their answers back.
#pragma once

#include <QByteArray>

struct _GDBusConnection;
struct _GDBusMessage;

class PortalNameHold
{
public:
    enum class Result { Held, Taken, NoBus };

    // Takes `name`. Taken: another picker serves already. NoBus: nothing was
    // done and the caller carries on as it would have without this.
    static Result take(const char *name, PortalNameHold **hold);

    // `successor` (a unique bus name) is already queued for the name.
    void handOver(const QByteArray &successor);

private:
    PortalNameHold() = default;
    static _GDBusMessage *filter(_GDBusConnection *connection, _GDBusMessage *message,
                                 int incoming, void *self);
    void passOn(_GDBusMessage *call);

    struct State;
    State *d = nullptr;
};
