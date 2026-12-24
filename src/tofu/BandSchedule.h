#pragma once

#include <QTime>

namespace tofu {

// The host owns the authorized 8888 session. This state machine never owns a socket.
class BandSchedule {
  public:
    static int target(QTime now, QTime start, QTime end) {
        if (!now.isValid() || !start.isValid() || !end.isValid())
            return 0;
        const bool infrared = end < start ? now >= start || now <= end : now >= start && now <= end;
        return infrared ? 1 : 2;
    }

    bool arm(QTime start, QTime end) {
        if (!start.isValid() || !end.isValid() || start == end || waiting)
            return false;
        from = start;
        until = end;
        confirmed = 0;
        enabled = true;
        return true;
    }

    void stop() {
        enabled = false;
        confirmed = 0;
    }
    void reset() {
        stop();
        waiting = 0;
    }
    int next(QTime now) {
        if (!enabled || waiting)
            return 0;
        const int code = target(now, from, until);
        if (!code || confirmed == code)
            return 0;
        waiting = code;
        return code;
    }
    bool requestVisible() {
        stop();
        if (waiting)
            return false;
        waiting = 2;
        return true;
    }
    bool finish(int code, bool success) {
        if (!waiting || waiting != code)
            return false;
        waiting = 0;
        if (success)
            confirmed = code;
        else
            stop();
        return true;
    }
    bool active() const { return enabled; }
    int pending() const { return waiting; }

  private:
    QTime from, until;
    bool enabled = false;
    int confirmed = 0;
    int waiting = 0;
};

} // namespace tofu
