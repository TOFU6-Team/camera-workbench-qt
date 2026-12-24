#pragma once
#include "desk/Store.h"

// Use a disposable database even if the calling UI already has records of every type.
inline bool checkFleetStore(Store &store) {
    Store fixture(":memory:");
    if (!fixture.error.isEmpty() || fixture.db.connectionName() == store.db.connectionName())
        return false;
    auto make = [](const QString &name, const QString &type) {
        Profile p;
        p.name = name;
        p.kind = type;
        p.ip = "192.0.2.30";
        return p;
    };
    const auto a = make("A", "IPC"), b = make("B", "IPC"), c = make("C", "NVR"), d = make("D", "GSS");
    if (!fixture.save(c) || !fixture.save(d) || !fixture.save(a) || !fixture.save(b))
        return false;
    auto snapshot = [&] {
        QMap<int, QJsonObject> result;
        for (const auto &p : fixture.profiles())
            result.insert(p.id, p.toJson());
        return result;
    };
    const auto rows = fixture.profiles();
    if (rows.size() != 4)
        return false;
    const QList<Profile> expected{rows.at(1), rows.at(0)};
    const QJsonArray batch{a.toJson(), make("E", "IPC").toJson()};
    auto modified = expected;
    modified[0].note = "changed";
    const auto before = snapshot();
    QSet<int> removed;
    int changes = 0;
    QObject context;
    QObject::connect(&fixture, &Store::devicesChanged, &context, [&] { ++changes; });
    QObject::connect(&fixture, &Store::deviceRemoved, &context,
                     [&](const Profile &p) { removed.insert(p.id); });
    fixture.permissions = 0;
    if (fixture.replaceProfiles("IPC", expected, batch))
        return false;
    fixture.permissions = 127;
    const auto collision = make("C", "IPC");
    auto bad = a.toJson();
    bad.insert("enabled", "false");
    if (fixture.replaceProfiles("IPC", expected, {}) || fixture.replaceProfiles("IPC", expected, {bad}) ||
        fixture.replaceProfiles("IPC", modified, batch) ||
        fixture.replaceProfiles("IPC", {expected.first()}, batch) ||
        fixture.replaceProfiles("IPC", {expected.first(), expected.first()}, batch) ||
        fixture.replaceProfiles("IPC", rows, batch) || fixture.replaceProfiles("ALL", {}, batch) ||
        fixture.replaceProfiles("IPC", expected, {a.toJson(), d.toJson()}) ||
        fixture.replaceProfiles("IPC", expected, {a.toJson(), collision.toJson()}) ||
        fixture.replaceProfiles("IPC", expected, {a.toJson(), a.toJson()}) || snapshot() != before ||
        changes || !removed.isEmpty())
        return false;
    if (!fixture.replaceProfiles("IPC", expected, batch) || changes != 1 ||
        removed != QSet<int>{expected.first().id, expected.last().id})
        return false;
    const auto after = snapshot();
    if (after.size() != 4 || after.value(rows.at(2).id) != rows.at(2).toJson() ||
        after.value(rows.at(3).id) != rows.at(3).toJson() || after.contains(expected.first().id) ||
        after.contains(expected.last().id) || !after.values().contains(batch.first().toObject()) ||
        !after.values().contains(batch.last().toObject()) || fixture.replaceProfiles("IPC", expected, batch))
        return false;
    qInfo() << "PASS CSV atomic category replacement, stale snapshot, permissions, IDs and rollback";
    return snapshot() == after && changes == 1;
}
