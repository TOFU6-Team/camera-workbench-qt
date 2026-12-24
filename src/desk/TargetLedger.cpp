#include "TargetLedger.h"
#include "Language.h"
#include "Store.h"

namespace desk::targets {
// A complete device day contributes exactly 24 x 4 values, including explicit zeros.
// Keep the receiver's raw counters. A dashboard deletion records their high water
// mark so later local messages can appear again without reintroducing old counts.
QString reportSource() {
    return QStringLiteral(
        "(SELECT b.hour,b.source,b.channel,b.class_id,b.kind,"
        "CASE WHEN b.kind='设备日统计' THEN b.amount ELSE b.amount-COALESCE(c.amount,0) END AS amount "
        "FROM hourly b LEFT JOIN hourly c ON b.hour=c.hour AND b.channel=c.channel AND "
        "b.source=c.source AND b.class_id=c.class_id AND c.kind='报表已清' "
        "WHERE b.kind='设备日统计' OR (b.kind='统计' AND (c.hour IS NULL OR b.amount>c.amount) "
        "AND NOT EXISTS (SELECT 1 FROM hourly d WHERE d.hour=b.hour AND d.channel=b.channel AND "
        "d.source=b.source AND d.class_id=b.class_id AND d.kind='设备日统计'))) AS report");
}

namespace {
struct Scope {
    QString where = " AND class_id BETWEEN 161 AND 164";
    QVariantList args;
    Scope(QDate day, const QString &ip, int ch) {
        if (day.isValid()) {
            where += " AND hour>=? AND hour<?";
            args << day.toString(Qt::ISODate) << day.addDays(1).toString(Qt::ISODate);
        }
        if (!ip.isEmpty()) {
            where += " AND source=?";
            args << ip;
        }
        if (ch >= 0) {
            where += " AND channel=?";
            args << ch;
        }
    }
    QSqlQuery run(Store &store, const QString &statement, const QString &suffix = {}) const {
        QSqlQuery q(store.db);
        q.setForwardOnly(true);
        if (q.prepare(statement + where + suffix)) {
            for (const auto &value : args)
                q.addBindValue(value);
            q.exec();
        }
        return q;
    }
    // A count alone cannot detect another writer replacing a day during confirmation.
    QByteArray snapshot(Store &store, bool deviceOnly) const {
        auto q = run(store,
                     QStringLiteral("SELECT hour,source,channel,class_id,kind,amount FROM hourly WHERE ") +
                         (deviceOnly ? "kind='设备日统计'" : "kind IN ('统计','设备日统计','报表已清')"),
                     " ORDER BY hour,source,channel,class_id,kind");
        QCryptographicHash digest(QCryptographicHash::Sha256);
        while (q.next()) {
            QByteArray encoded;
            QDataStream row(&encoded, QIODevice::WriteOnly);
            for (int i = 0; i < 6; ++i)
                row << q.value(i).toString();
            digest.addData(encoded);
        }
        return q.isActive() && !q.lastError().isValid() ? digest.result() : QByteArray{};
    }
};
bool confirm(QWidget *owner, const QString &name, const QString &title, const QString &text) {
    QMessageBox box(QMessageBox::Warning, title, text, QMessageBox::Yes | QMessageBox::No, owner);
    box.setObjectName(name);
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::No);
    box.button(QMessageBox::Yes)->setObjectName(name + "Yes");
    box.button(QMessageBox::No)->setObjectName(name + "No");
    return box.exec() == QMessageBox::Yes;
}
QString changed() {
    return ui::text("条件、权限或报表已变化。未修改报表，请重新确认。");
}
QString failed() {
    return ui::text("报表操作失败，请检查工作库。");
}
} // namespace

QString synchronize(QWidget *dialog, Store &store, const QString &ip, int port, int channel,
                    const tofu::TargetHistory::Days &days, const std::function<bool()> &valid,
                    bool &applied) {
    applied = false;
    if (!valid() || store.permissions != 127 || days.isEmpty() || days.size() > 366 || channel < 1 ||
        ip.isEmpty() || port < 1)
        return changed();
    const auto user = store.operatorName, connection = store.db.connectionName();
    QList<Scope> scopes;
    QStringList dates;
    QList<QByteArray> before;
    for (auto it = days.cbegin(); it != days.cend(); ++it) {
        if (!it.key().isValid() || !it.key().addDays(1).isValid() || it.value().size() != 24)
            return failed();
        scopes << Scope(it.key(), ip, channel);
        dates << it.key().toString(Qt::ISODate);
        before << scopes.last().snapshot(store, true);
        if (before.last().isEmpty())
            return failed();
    }
    const auto question = ui::text("%1:%2 · 通道 %3\n将按设备日期替换 %4 天的仪表盘计数，每天 24 小时。"
                                   "同一 IP 和通道的本机计数不再叠加，其他来源和报文明细保留。是否继续？")
                              .arg(ip)
                              .arg(port)
                              .arg(channel)
                              .arg(days.size());
    QMessageBox box(QMessageBox::Question, ui::text("应用设备统计"), question,
                    QMessageBox::Yes | QMessageBox::No, dialog);
    box.setObjectName("statisticsSyncConfirm");
    box.setTextFormat(Qt::PlainText);
    box.setDefaultButton(QMessageBox::No);
    box.setInformativeText(
        dates.size() <= 4
            ? dates.join(", ")
            : ui::text("首日 %1，末日 %2。仅替换详情列出的日期。").arg(dates.first(), dates.last()));
    if (dates.size() > 4)
        box.setDetailedText(dates.join('\n'));
    box.button(QMessageBox::Yes)->setObjectName("statisticsSyncYes");
    box.button(QMessageBox::No)->setObjectName("statisticsSyncNo");
    if (box.exec() != QMessageBox::Yes)
        return ui::text("已取消，报表未更改。");
    if (!valid() || store.permissions != 127 || store.operatorName != user ||
        store.db.connectionName() != connection)
        return changed();
    if (!store.db.transaction())
        return failed();
    QSqlQuery insert(store.db);
    bool ok = insert.prepare("INSERT INTO hourly(hour,source,kind,class_id,amount,channel) "
                             "VALUES (?,?,'设备日统计',?,?,?)");
    int index = 0;
    for (auto day = days.cbegin(); ok && day != days.cend(); ++day, ++index) {
        const auto &scope = scopes[index];
        if (scope.snapshot(store, true) != before[index]) {
            store.db.rollback();
            return changed();
        }
        ok = scope.run(store, "DELETE FROM hourly WHERE kind='设备日统计'").isActive();
        for (int h = 0; ok && h < 24; ++h) {
            insert.bindValue(0, dates[index] + QString(" %1").arg(h, 2, 10, QChar('0')));
            insert.bindValue(1, ip);
            insert.bindValue(4, channel);
            for (int i = 0; ok && i < 4; ++i) {
                const int n = day.value().at(h)[i];
                insert.bindValue(2, 161 + i);
                insert.bindValue(3, n);
                ok = n >= 0 && insert.exec();
            }
        }
    }
    if (!ok || !valid() || !store.db.commit()) {
        store.db.rollback();
        return failed();
    }
    applied = true;
    store.log("用户操作", QString("上载 AI 数据 · %1:%2 · %3").arg(ip).arg(port).arg(dates.join(", ")), ip,
              channel);
    return ui::text("已应用 %1 天设备统计。报文明细未改动。").arg(dates.size());
}

QString erase(QWidget *parent, Store &store, bool all, QDate day, const QString &source, int channel,
              const std::function<bool()> &valid) {
    if (!valid() || store.permissions != 127)
        return changed();
    const auto user = store.operatorName, connection = store.db.connectionName();
    const auto stillValid = [&] {
        return valid() && store.permissions == 127 && user == store.operatorName &&
               connection == store.db.connectionName();
    };
    const auto scopeText = ui::text("%1，%2").arg(channel < 0 ? ui::text("全部通道")
                                                  : channel   ? ui::text("通道 %1").arg(channel)
                                                              : ui::text("未绑定通道"),
                                                  source.isEmpty() ? ui::text("所有来源")
                                                                   : ui::text("来源完全匹配 %1").arg(source));
    if (!all) {
        QDialog picker(parent);
        picker.setObjectName("statisticsDateDialog");
        picker.setWindowTitle(ui::text("删除单日统计"));
        QVBoxLayout layout(&picker);
        auto *label = new QLabel(scopeText);
        label->setTextFormat(Qt::PlainText);
        layout.addWidget(label);
        auto *date = new QDateEdit(day);
        date->setCalendarPopup(true);
        date->setDisplayFormat("yyyy-MM-dd");
        date->setObjectName("statisticsDeleteDate");
        layout.addWidget(date);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setObjectName("statisticsDateOk");
        buttons->button(QDialogButtonBox::Cancel)->setObjectName("statisticsDateCancel");
        QObject::connect(buttons, &QDialogButtonBox::accepted, &picker, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &picker, &QDialog::reject);
        layout.addWidget(buttons);
        if (picker.exec() != QDialog::Accepted)
            return {};
        day = date->date();
    }
    if (!stillValid() || (!all && !day.isValid()))
        return changed();
    const Scope scope(all ? QDate() : day, all ? QString() : source, all ? -1 : channel);
    const auto before = scope.snapshot(store, false);
    auto count = scope.run(store, "SELECT count(*) FROM " + reportSource() + " WHERE 1=1");
    if (before.isEmpty() || !count.next())
        return failed();
    const auto cells = count.value(0).toLongLong();
    count.finish();
    if (!cells)
        return ui::text("没有匹配的报表记录。删除单日统计时请填写完整来源地址。");
    const auto range = all ? ui::text("所有日期、所有通道和所有来源，忽略当前筛选条件")
                           : day.toString(Qt::ISODate) + " · " + scopeText;
    if (!confirm(
            parent, all ? "statisticsClearConfirm" : "statisticsDeleteConfirm",
            ui::text(all ? "清空统计报表" : "删除单日统计"),
            ui::text("%1\n从仪表盘和报表移除 %2 项小时分类计数。保留原始报文、已存设备记录和告警。是否继续？")
                .arg(range)
                .arg(cells)))
        return {};
    if (!stillValid())
        return changed();
    if (!store.db.transaction())
        return failed();
    if (before != scope.snapshot(store, false)) {
        store.db.rollback();
        return changed();
    }
    const auto removed = scope.run(store, "DELETE FROM hourly WHERE kind IN ('设备日统计','报表已清')");
    if (!removed.isActive() ||
        !scope
             .run(store, "INSERT INTO hourly(hour,source,channel,class_id,kind,amount) "
                         "SELECT hour,source,channel,class_id,'报表已清',amount FROM hourly "
                         "WHERE kind='统计'")
             .isActive() ||
        !stillValid() || !store.db.commit()) {
        store.db.rollback();
        return failed();
    }
    store.log("用户操作", QString(all ? "清空统计报表 · %1" : "删除单日统计 · %1").arg(range),
              all ? QString() : source, all ? 0 : channel);
    return ui::text("报表已更新，报文明细未改动。");
}
} // namespace desk::targets
