#include "return_key.h"
#include "desk/ConsoleStyle.h"
#include "desk/Access.h"
#include "desk/Fleet.h"
#include "onvif/OnvifPage.h"
#include <QtNetwork>
#include <QtWidgets>

namespace {
void spin(int ms) {
    QEventLoop l;
    QTimer::singleShot(ms, &l, &QEventLoop::quit);
    l.exec();
}
bool waitUntil(std::function<bool()> ready, int ms = 3000) {
    QElapsedTimer t;
    t.start();
    while (!ready() && t.elapsed() < ms)
        spin(20);
    return ready();
}
#define ASSERT_OK(e)                                                                                         \
    do {                                                                                                     \
        if (!(e)) {                                                                                          \
            qCritical() << "failure at" << __LINE__ << #e;                                                   \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
void clickCell(QAbstractItemView *view, const QModelIndex &index, bool twice = false) {
    view->setFocus(Qt::MouseFocusReason);
    view->scrollTo(index);
    auto *viewport = view->viewport();
    const auto point = view->visualRect(index).center();
    auto event = [&](QEvent::Type type, Qt::MouseButtons held) {
        QMouseEvent mouse(type, point, viewport->mapToGlobal(point), Qt::LeftButton, held, Qt::NoModifier);
        QApplication::sendEvent(viewport, &mouse);
    };
    event(QEvent::MouseButtonPress, Qt::LeftButton);
    event(QEvent::MouseButtonRelease, Qt::NoButton);
    if (twice) {
        event(QEvent::MouseButtonDblClick, Qt::LeftButton);
        event(QEvent::MouseButtonRelease, Qt::NoButton);
    }
    spin(10);
}
bool tablePolicies(const QString &path) {
    Store store(path);
    QJsonArray batch;
    for (int i = 1; i <= 3; ++i) {
        Profile p;
        p.kind = i == 3 ? "GSS" : "IPC";
        p.name = "test-" + QString::number(i);
        p.ip = "127.0.0." + QString::number(i);
        p.located = true;
        p.lon = -81.1234567;
        batch.append(p.toJson());
    }
    ASSERT_OK(store.importProfiles(batch));
    QSettings().setValue("desktop/tablePolicy", 1);
    Fleet fleet(store);
    fleet.resize(1200, 810);
    fleet.show();
    spin(40);
    auto *tree = fleet.findChild<QTreeWidget *>("fleetTree");
    auto *name = fleet.findChild<QLineEdit *>("fleetName");
    auto *ip = fleet.findChild<QLineEdit *>("fleetIp");
    auto *save = fleet.findChild<QPushButton *>("fleetSave");
    auto *remove = fleet.findChild<QPushButton *>("fleetRemove");
    auto *undo = fleet.findChild<QPushButton *>("fleetUndo");
    auto *add = fleet.findChild<QPushButton *>("fleetNew");
    ASSERT_OK(tree && name && ip && save && remove && undo && add && tree->isVisible() &&
              tree->selectionMode() == QAbstractItemView::SingleSelection);
    auto inlineEdit = [&]() -> QLineEdit * {
        for (auto *line : tree->findChildren<QLineEdit *>("fleetCellEditor"))
            if (line->isVisible())
                return line;
        return nullptr;
    };
    auto enter = [&](const QString &value) {
        auto *line = inlineEdit();
        if (!line)
            return false;
        line->setText(value);
        QKeyEvent key(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(line, &key);
        spin(20);
        return !inlineEdit();
    };
    auto row = [&](int i, int column = 0, bool twice = false) {
        auto *group = tree->topLevelItem(0);
        if (!group || !group->child(i))
            return false;
        clickCell(tree, tree->indexFromItem(group->child(i), column), twice);
        return true;
    };
    auto confirm = [&](std::function<void()> action, bool yes, const QString &label) {
        QTimer answer;
        answer.setSingleShot(true);
        bool seen = false;
        QObject::connect(&answer, &QTimer::timeout, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("Missing editing confirmation");
            seen = box->text().contains(label) && box->defaultButton() == box->button(QMessageBox::No);
            box->button(yes ? QMessageBox::Yes : QMessageBox::No)->click();
        });
        answer.start(5);
        action();
        return seen;
    };
    ASSERT_OK(row(0) && inlineEdit() && name->text() == "test-1");
    inlineEdit()->setText("draft");
    ASSERT_OK(confirm([&] { row(1); }, false, "放弃") && name->text() == "draft" &&
              ip->text() == "127.0.0.1" && store.profiles().first().name == "test-1");
    ASSERT_OK(confirm([&] { row(1, 1); }, true, "放弃") && name->text() == "test-2" && inlineEdit());
    inlineEdit()->setText("127.0.0.22");
    fleet.setTablePolicy(2);
    ASSERT_OK(!inlineEdit() && ip->text() == "127.0.0.22" && save->isEnabled() && save->isVisible() &&
              tree->selectionMode() == QAbstractItemView::MultiSelection);
    save->click();
    const auto after = store.profiles();
    ASSERT_OK(after.size() == 3 && after[0].toJson() == batch.first().toObject() &&
              after[1].ip == "127.0.0.22" && after[1].lon == -81.1234567);
    ASSERT_OK(row(0) && !inlineEdit() && tree->selectedItems().size() == 2);
    ASSERT_OK(row(0, 0, true) && inlineEdit() && tree->selectedItems().size() == 2);
    ASSERT_OK(enter("test-1a") && name->text() == "test-1a" && store.profiles().first().name == "test-1");
    undo->click();
    ASSERT_OK(name->text() == "test-1");
    fleet.setTablePolicy(1);
    ASSERT_OK(tree->selectedItems().size() == 1 && name->text() == "test-1");
    fleet.setKindFilter("GSS");
    ASSERT_OK(row(0, 3) && inlineEdit() && name->text() == "test-3");
    ASSERT_OK(enter("demo"));
    save->click();
    ASSERT_OK(store.profiles().last().vendor == "demo");
    fleet.setKindFilter({});
    fleet.setTablePolicy(0);
    int routed = 0;
    QObject::connect(&fleet, &Fleet::selected, &fleet, [&](const Profile &p, int action) {
        if (!action && p.name == "test-2")
            ++routed;
    });
    ASSERT_OK(row(1, 0, true) && routed == 1 && !inlineEdit());
    fleet.setTablePolicy(2);
    ASSERT_OK(row(0) && tree->selectedItems().size() == 2 && remove->isEnabled() && remove->isVisible());
    ASSERT_OK(confirm([&] { remove->click(); }, false, "2 条") && store.profiles().size() == 3);
    ASSERT_OK(confirm([&] { remove->click(); }, true, "2 条") && store.profiles().size() == 1 &&
              store.profiles().first().name == "test-3");
    ASSERT_OK(row(0) && name->text() == "test-3");
    add->click();
    ASSERT_OK(name->text().isEmpty() && tree->selectedItems().isEmpty() && !remove->isEnabled());
    QSettings().remove("desktop/tablePolicy");
    qInfo()
        << "PASS IPC and GSS table policies, draft isolation, switching, undo and confirmed batch removal";
    return true;
}

struct Simulator {
    QUdpSocket server;
    QSet<QString> ids;
    QStringList variants;
    bool silent = false;
    QString scope = "onvif://www.onvif.org/name/Littro%20Camera";
    QString extraAddress, service;
    QStringList senders;
    QStringList probeBodies;
    void read() {
        while (server.hasPendingDatagrams()) {
            const auto p = server.receiveDatagram();
            senders << p.senderAddress().toString();
            const auto xml = p.data();
            if (!p.senderAddress().isLoopback() || xml.contains("Password") || xml.contains("Username"))
                continue;
            QXmlStreamReader reader(xml);
            QString id, type;
            while (!reader.atEnd()) {
                reader.readNext();
                if (!reader.isStartElement())
                    continue;
                if (reader.name().toString() == "MessageID")
                    id = reader.readElementText();
                else if (reader.name().toString() == "Types")
                    type = reader.readElementText().section(':', -1);
            }
            if (reader.hasError() || id.isEmpty() || ids.contains(id))
                continue;
            ids.insert(id);
            variants.append(type + (xml.contains("ReplyTo") ? "+reply" : ""));
            probeBodies << (xml.contains("Scopes") && !xml.contains("mustUnderstand")   ? "scope"
                            : !xml.contains("Scopes") && xml.contains("mustUnderstand") ? "anonymous"
                                                                                        : "bad");
            if (silent)
                continue;
            auto reply = [&](QString responseID, QString addr) {
                const auto packet =
                    QString("<Envelope><Header><RelatesTo>%1</RelatesTo></Header><Body><ProbeMatches>"
                            "<ProbeMatch><XAddrs>%2</XAddrs><Scopes>%3</Scopes></ProbeMatch>"
                            "</ProbeMatches></Body></Envelope>")
                        .arg(responseID, addr, scope)
                        .toUtf8();
                server.writeDatagram(packet, p.senderAddress(), p.senderPort());
            };
            QString addr = "http://127.0.0.1:8000/onvif/device_service";
            if (!service.isEmpty())
                addr = service;
            reply(id + "-stale", addr);
            reply(id, "http://127.0.0.2:8000/other");
            reply(id, addr + extraAddress);
            reply(id, addr + extraAddress);
        }
    }
};
bool exercise(QDialog *dialog, Simulator &s, bool multi, const QString &dir) {
    auto b = [&](QString name) { return dialog->findChild<QPushButton *>("search" + name); };
    auto tap = [&](QString name) {
        auto *w = b(name);
        if (!w || !w->isEnabled() || !w->isVisible())
            return false;
        w->click();
        return true;
    };
    auto *ip = dialog->findChild<QLineEdit *>("searchDeviceIP");
    auto *table = dialog->findChild<QTableWidget *>("searchResults");
    auto *mask = dialog->findChild<QComboBox *>("searchFilter");
    auto *interval = dialog->findChild<QComboBox *>("searchInterval");
    auto *clear = dialog->findChild<QComboBox *>("searchClear");
    ASSERT_OK(ip && table && mask && interval && clear);
    ip->setText("bad ip");
    ASSERT_OK(tap("One") && b("One")->isEnabled() && !b("Stop")->isEnabled());
    ip->setText("127.0.0.1");
    if (multi) {
        ASSERT_OK(interval->isEditable() && interval->currentText() == "500" && interval->count() == 5);
        ASSERT_OK(clear->currentData().toBool() && clear->count() == 2);
        interval->setCurrentText("120");
        mask->setCurrentText(":8000");
        ASSERT_OK(tap("All") && !b("One")->isEnabled());
        ASSERT_OK(waitUntil([&] { return s.variants.size() == 4 && b("One")->isEnabled(); }));
        ASSERT_OK(s.variants == QStringList({"NetworkVideoTransmitter", "Device", "Device+reply",
                                             "NetworkVideoDisplay+reply"}));
        ASSERT_OK(table->rowCount() == 1);
        ASSERT_OK(s.probeBodies == QStringList({"scope", "scope", "anonymous", "anonymous"}));
        clear->setCurrentIndex(1);
        s.silent = true;
        // begin() sends synchronously. Stop in the same event turn: spinning the GUI
        // to receive that datagram can also send the next probe before Stop runs.
        const auto before = s.ids.size();
        ASSERT_OK(tap("All") && b("Stop")->isEnabled() && !b("One")->isEnabled());
        ASSERT_OK(tap("Stop") && !b("Stop")->isEnabled() && b("One")->isEnabled());
        ASSERT_OK(waitUntil([&] { return s.ids.size() > before; }));
        spin(310); // More than two 120 ms retransmission intervals.
        s.read();
        qInfo() << "Stopped discovery: new probes" << s.ids.size() - before << "rows" << table->rowCount();
        ASSERT_OK(s.ids.size() == before + 1);
        ASSERT_OK(table->rowCount() == 1 && table->item(0, 0) && table->item(0, 0)->text() == "127.0.0.1");
        table->clearSelection();
        ASSERT_OK(!b("Pick")->isEnabled());
        ASSERT_OK(tap("SelectAll") && b("Pick")->isEnabled());
        ASSERT_OK(dialog->grab().save(dir + "/discovery.png"));
    } else {
        s.silent = false;
        mask->setCurrentText(":80");
        ASSERT_OK(tap("One") && waitUntil([&] { return b("One")->isEnabled(); }));
        ASSERT_OK(table->rowCount() == 0 && !b("Pick")->isEnabled());
        ASSERT_OK(s.variants.last() == "Device" && s.probeBodies.last() == "scope");
        mask->setCurrentText("none");
        ASSERT_OK(tap("One") && waitUntil([&] { return table->rowCount() == 1; }));
    }
    ASSERT_OK(tap("Pick"));
    return true;
}
bool discoveryOptions(Simulator &s) {
    const auto before = s.ids.size();
    QTcpServer observer;
    observer.setProxy(QNetworkProxy::NoProxy);
    ASSERT_OK(observer.listen(QHostAddress::LocalHost, 0));
    QStringList seeded{"invalid", "http://user:pass@127.0.0.1/"};
    for (int i = 2; i <= 23; ++i)
        seeded << "127.0.0." + QString::number(i);
    QSettings().setValue("discovery/history", seeded);
    QSettings().setValue("discovery/address", "127.0.0.3");
    const QString service = QString("https://127.0.0.1:%1/vendor/service").arg(observer.serverPort());
    QList<QUrl> accepted;
    auto accept = [&](const QList<QUrl> &urls) {
        accepted = urls;
        return true;
    };
    {
        // Only the known-URL path is exercised in this settings round-trip. No UDP button is activated.
        QScopedPointer<QWidget> panel(discovery::embedded(accept));
        panel->show();
        auto *advanced = panel->findChild<QCheckBox *>("searchAdvanced");
        ASSERT_OK(advanced && advanced->isVisible() && !advanced->isChecked());
        advanced->click();
        auto *recent = panel->findChild<QComboBox *>("searchDeviceHistory");
        auto *add = panel->findChild<QPushButton *>("searchOne");
        auto *rows = panel->findChild<QTableWidget *>("searchResults");
        ASSERT_OK(recent && recent->isEditable() && recent->count() == 16);
        ASSERT_OK(recent->currentText() == "127.0.0.3" && recent->itemText(1) == "127.0.0.2" &&
                  recent->itemText(2) == "127.0.0.4");
        for (const auto *bad : {"http://user:pass@127.0.0.1/", "https://127.0.0.1:0/",
                                "http://127.0.0.1?token=q", "http://127.0.0.1/%0A", "http://127.1/test",
                                "http://127.0.0.1/#bad", "http://localhost/onvif"}) {
            recent->setEditText(bad);
            add->click();
            ASSERT_OK(!rows->rowCount() && recent->count() == 16);
        }
        recent->setEditText(service);
        ASSERT_OK(!rows->rowCount() && add->text() == "手工录入");
        add->click();
        ASSERT_OK(rows->rowCount() == 1 && rows->item(0, 2)->text() == service &&
                  rows->item(0, 0)->checkState() == Qt::Checked);
        ASSERT_OK(accepted.isEmpty() && recent->currentText() == service);
        panel->findChild<QPushButton *>("searchAddCurrent")->click();
        ASSERT_OK(accepted == QList<QUrl>{QUrl(service)});
        spin(80);
        ASSERT_OK(!observer.hasPendingConnections() && s.ids.size() == before);
    }
    QScopedPointer<QWidget> panel(discovery::embedded(accept, s.server.localPort()));
    panel->show();
    auto combo = [&](QString name) { return panel->findChild<QComboBox *>("search" + name); };
    auto tap = [&](QString name) { panel->findChild<QPushButton *>("search" + name)->click(); };
    auto *recent = combo("DeviceHistory");
    auto *local = combo("LocalIP");
    auto *rows = panel->findChild<QTableWidget *>("searchResults");
    auto *original = panel->findChild<QCheckBox *>("searchOriginal");
    ASSERT_OK(recent->isVisible() && panel->findChild<QCheckBox *>("searchAdvanced")->isChecked());
    ASSERT_OK(recent->count() == 16 && recent->itemText(0) == "127.0.0.1" &&
              recent->itemText(1) == "127.0.0.3");
    for (int i = 0; i < 16; ++i)
        ASSERT_OK(recent->itemText(i).startsWith("127.0.0."));
    ASSERT_OK(local && local->isEditable() && local->currentText() == "127.0.0.1" && original);
    local->setEditText("127.0.0.4");
    tap("One");
    local->setEditText("127.0.0.1");
    for (const auto &invalid : {"", "99", "3001"}) {
        combo("Interval")->setEditText(invalid);
        tap("All");
    }
    combo("Interval")->setCurrentIndex(0);
    original->click();
    QKeyEvent key(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(recent->lineEdit(), &key);
    spin(80);
    ASSERT_OK(!rows->rowCount() && s.ids.size() == before && original->isChecked());
    s.scope = "onvif://www.onvif.org/hardware/LSP onvif://www.onvif.org/name/Generic";
    tap("One");
    ASSERT_OK(waitUntil([&] { return s.ids.size() == before + 1; }));
    spin(80);
    ASSERT_OK(!rows->rowCount());
    tap("Stop");
    s.scope = "onvif://www.onvif.org/name/lIttro%20Camera";
    s.extraAddress = " https://127.0.0.1:2000/good";
    combo("Filter")->setCurrentText(":2000");
    tap("One");
    ASSERT_OK(waitUntil([&] { return rows->rowCount() == 1; }));
    ASSERT_OK(rows->item(0, 2)->text() == "https://127.0.0.1:2000/good" &&
              rows->item(0, 3)->text() == "lIttro Camera" && rows->item(0, 0)->checkState() == Qt::Checked);
    tap("Stop");
    tap("Unmark");
    s.scope = "onvif://www.onvif.org/name/LSP-1";
    s.extraAddress = " http://127.0.0.1/service";
    combo("Filter")->setCurrentText(":80");
    tap("One");
    ASSERT_OK(waitUntil([&] { return rows->rowCount() == 1; }));
    ASSERT_OK(rows->item(0, 2)->text() == "http://127.0.0.1/service" &&
              rows->item(0, 0)->checkState() == Qt::Unchecked);
    tap("Stop");
    s.scope = "onvif://www.onvif.org/name/LSP%20Camera";
    s.extraAddress.clear();
    QSettings().remove("discovery");
    qInfo() << "PASS known URL without network, address history and checks, editable adapter and interval, "
               "scope names, multiple service addresses and new row selection";
    return true;
}
bool profileEndpoints(const QString &dbPath) {
    Store store(dbPath);
    ASSERT_OK(store.error.isEmpty());
    Profile profile;
    profile.name = "device";
    profile.kind = "IPC";
    profile.ip = "127.0.0.1";
    ASSERT_OK(profile.validate().isEmpty() && !profile.toJson().contains("onvifEndpoint"));
    for (const auto *value :
         {"http://user:pass@127.0.0.1/device", "https://user@127.0.0.1/", "https://127.0.0.2/device",
          "http://127.0.0.1:0/device", "http://127.0.0.1/path?key=example", "http://127.0.0.1/path#fragment",
          "http://127.0.0.1//bad", "http://127.0.0.1/%0a", "rtsp://127.0.0.1/device"}) {
        profile.onvifEndpoint = value;
        ASSERT_OK(!profile.validate().isEmpty() && !store.importProfiles({profile.toJson()}));
    }
    auto malformed = profile.toJson();
    malformed.insert("onvifEndpoint", 80);
    ASSERT_OK(!store.importProfiles({malformed}) && store.profiles().isEmpty());
    QTcpServer observer;
    observer.setProxy(QNetworkProxy::NoProxy);
    ASSERT_OK(observer.listen(QHostAddress::LocalHost, 0));
    profile.onvifEndpoint = QString("https://127.0.0.1:%1/custom/service").arg(observer.serverPort());
    ASSERT_OK(store.importProfiles({profile.toJson()}));
    const auto saved = store.profiles().value(0);
    ASSERT_OK(saved.onvifEndpoint == profile.onvifEndpoint);
    OnvifPage page;
    auto *host = page.findChild<QLineEdit *>("onvifHost");
    auto *path = page.findChild<QLineEdit *>("onvifPath");
    auto *port = page.findChild<QSpinBox *>("onvifPort");
    auto *secure = page.findChild<QCheckBox *>("onvifHttps");
    ASSERT_OK(host && path && port && secure);
    page.setProfileEndpoint(saved.ip, saved.onvifEndpoint);
    page.show();
    spin(100);
    ASSERT_OK(host->text() == saved.ip && path->text() == "/custom/service");
    ASSERT_OK(port->value() == observer.serverPort() && secure->isChecked() &&
              !observer.hasPendingConnections());
    for (const auto &endpoint : {saved.onvifEndpoint, QString()}) {
        page.setProfileEndpoint("127.0.0.2", endpoint);
        ASSERT_OK(host->text() == "127.0.0.2" && path->text() == "/onvif/device_service");
        ASSERT_OK(port->value() == 80 && !secure->isChecked());
    }
    qInfo() << "PASS ONVIF profile fields, import validation, no automatic requests and reset";
    return true;
}

bool embeddedSearch(Simulator &s, const QString &dbPath, const QString &out) {
    ASSERT_OK(profileEndpoints(dbPath + ".endpoints"));
    Store store(dbPath);
    ASSERT_OK(store.error.isEmpty());
    QSettings().remove("discovery/showIPC");
    QSettings().remove("discovery/showGSS");
    s.silent = false;
    {
        Fleet fleet(store, s.server.localPort());
        fleet.resize(1130, 794);
        fleet.setKindFilter("IPC");
        fleet.show();
        spin(50);
        auto *toggle = fleet.findChild<QPushButton *>("fleetToggleSearch");
        auto *pane = fleet.findChild<QWidget *>("fleetSearchPane");
        auto *results = pane->findChild<QTableWidget *>("searchResults");
        auto *ip = pane->findChild<QLineEdit *>("searchDeviceIP");
        auto *type = fleet.findChild<QComboBox *>("fleetIpcType");
        auto btn = [&](const QString &name) { return pane->findChild<QPushButton *>("search" + name); };
        ASSERT_OK(type && ip && toggle && results && toggle->isChecked() && pane->isVisible());
        auto *advanced = pane->findChild<QCheckBox *>("searchAdvanced");
        ASSERT_OK(advanced && advanced->isVisible() && !advanced->isChecked() && !ip->isVisible() &&
                  !btn("One")->isVisible() && results->isColumnHidden(2) && results->isColumnHidden(3) &&
                  !results->isColumnHidden(6) && btn("ReadStream")->isVisible());
        ASSERT_OK(btn("AddCurrent")->isEnabled() && !btn("AddChecked")->isEnabled());
        btn("AddCurrent")->click();
        spin(60);
        auto *tip = fleet.findChild<QWidget *>("infoMessage");
        ASSERT_OK(tip && tip->isVisible() &&
                  pane->findChild<QLabel *>("searchStatus")->text().contains("请先选中要添加的设备"));
        ASSERT_OK(fleet.grab().save(out + "/empty-current.png") &&
                  tip->grab().save(out + "/empty-popup.png"));
        tip->findChild<QToolButton *>("infoClose")->click();
        advanced->click();
        ASSERT_OK(ip->isVisible() && !results->isColumnHidden(2) && !results->isColumnHidden(3));
        QTimer::singleShot(50, &fleet, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *rows = dialog->findChild<QTableWidget *>("searchResults");
            dialog->findChild<QLineEdit *>("searchDeviceIP")->setText("127.0.0.1");
            dialog->findChild<QPushButton *>("searchOne")->click();
            if (!waitUntil([&] { return rows->rowCount() == 1; }))
                return dialog->reject();
            dialog->findChild<QPushButton *>("searchPick")->click();
        });
        fleet.findChild<QPushButton *>("fleetDiscover")->click();
        auto *service = fleet.findChild<QLineEdit *>("fleetOnvifEndpoint");
        ASSERT_OK(service && service->text() == "http://127.0.0.1:8000/onvif/device_service" &&
                  type->currentText() == "AI-Camera");
        ASSERT_OK(store.profiles().isEmpty());
        fleet.findChild<QPushButton *>("fleetUndo")->click();
        ASSERT_OK(service->text().isEmpty());
        ip->setText("127.0.0.1");
        btn("One")->click();
        ASSERT_OK(waitUntil([&] { return results->rowCount() == 1; }));
        ASSERT_OK(results->item(0, 1)->text() == "127.0.0.1");
        btn("Stop")->click();
        // The second row only exercises UI selection. The UDP fixture is always bound to 127.0.0.1.
        results->insertRow(1);
        auto *cell = new QTableWidgetItem;
        cell->setCheckState(Qt::Unchecked);
        results->setItem(1, 0, cell);
        results->setItem(1, 1, new QTableWidgetItem("127.0.0.2"));
        results->setItem(1, 2, new QTableWidgetItem("http://127.0.0.2/onvif/device_service"));
        auto accept = [&](QString id, bool yes, int key = 0) {
            bool asked = false;
            QTimer timer;
            timer.setSingleShot(true);
            QObject::connect(&timer, &QTimer::timeout, [&] {
                auto *message = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!message)
                    return;
                auto *choice = message->findChild<QComboBox *>("searchImportType");
                auto *cancel = message->findChild<QPushButton *>("searchImportCancel");
                auto *go = message->findChild<QPushButton *>("searchImportConfirm");
                auto *table = message->findChild<QTableWidget *>("searchImportRows");
                if (!choice || !cancel || !go || !table)
                    return message->reject();
                asked = cancel->isDefault() && choice->currentData() == "AI-Camera" &&
                        table->item(0, 3)->text() == "原版模板" &&
                        table->item(0, 4)->text() == "rtsp://" + table->item(0, 0)->text() + ":554/live/1" &&
                        table->item(0, 5)->text().endsWith(":554/live/2");
                if (id == "AddChecked")
                    choice->setCurrentIndex(1);
                else if (yes)
                    asked &= message->grab().save(out + "/template-confirm.png");
                if (key)
                    asked &= returnCancels(message, go, go, cancel, key);
                else
                    (yes ? go : cancel)->click();
            });
            timer.start(50);
            btn(id)->click();
            return asked;
        };
        for (int key : {int(Qt::Key_Return), int(Qt::Key_Enter), 0})
            ASSERT_OK(accept("AddCurrent", false, key) && store.profiles().isEmpty() &&
                      results->currentRow() == 0);
        ASSERT_OK(accept("AddCurrent", true) && store.profiles().size() == 1 && results->currentRow() == 1);
        btn("Mark")->click();
        ASSERT_OK(btn("AddChecked")->isEnabled() && cell->checkState() == Qt::Checked);
        btn("Unmark")->click();
        ASSERT_OK(!btn("AddChecked")->isEnabled());
        cell->setCheckState(Qt::Checked);
        ASSERT_OK(accept("AddChecked", true) && store.profiles().size() == 2);
        btn("AddChecked")->click();
        ASSERT_OK(store.profiles().size() == 2);
        auto *tree = fleet.findChild<QTreeWidget *>("fleetTree");
        auto *first = tree->topLevelItem(0)->child(0);
        tree->setCurrentItem(first);
        spin(50);
        ASSERT_OK(type->isEnabled() && type->currentIndex() == 1);
        ASSERT_OK(store.profiles().first().main == "rtsp://127.0.0.1:554/live/1" &&
                  store.profiles().first().sub == "rtsp://127.0.0.1:554/live/2" &&
                  store.profiles().last().ipcType == "Littro-IPC");
        type->setCurrentIndex(0);
        auto *save = fleet.findChild<QPushButton *>("fleetSave");
        ASSERT_OK(save && save->isEnabled());
        save->click();
        spin(50);
        ASSERT_OK(store.profiles().first().ipcType.isEmpty());
        const auto endpoint = store.profiles().first().onvifEndpoint;
        ASSERT_OK(endpoint == "http://127.0.0.1:8000/onvif/device_service");
        ASSERT_OK(fleet.findChild<QLineEdit *>("fleetOnvifEndpoint")->text() == endpoint);
        ASSERT_OK(store.profiles().last().onvifEndpoint == "http://127.0.0.2/onvif/device_service");
        ASSERT_OK(fleet.grab().save(out + "/inline-ipc-advanced.png"));
        advanced->click();
        ASSERT_OK(!ip->isVisible() && fleet.grab().save(out + "/inline-ipc.png"));
        toggle->click();
        ASSERT_OK(pane->isHidden() && !QSettings().value("discovery/showIPC").toBool());
        fleet.setKindFilter("GSS");
        ASSERT_OK(pane->isVisible() && toggle->isChecked() && results->isColumnHidden(6) &&
                  !btn("ReadStream")->isVisible());
        toggle->click();
        ASSERT_OK(pane->isHidden() && !toggle->isChecked());
        toggle->click();
        ASSERT_OK(pane->isVisible() && !results->rowCount());
        btn("All")->click();
        auto *count = pane->findChild<QLabel *>("searchCount");
        ASSERT_OK(count && count->text().contains("2 秒"));
        ASSERT_OK(waitUntil([&] { return results->rowCount() == 1; }));
        ASSERT_OK(fleet.grab().save(out + "/inline-gss.png"));
        btn("Stop")->click();
        ASSERT_OK(count->text().contains("1 个设备"));
        btn("All")->click();
        ASSERT_OK(waitUntil([&] { return results->rowCount() == 1; }));
        fleet.setKindFilter("NVR");
        ASSERT_OK(toggle->isHidden() && pane->isHidden() && !results->rowCount());
        const auto seen = s.ids.size();
        spin(570);
        ASSERT_OK(s.ids.size() == seen);
    }
    Fleet restored(store, s.server.localPort());
    restored.show();
    restored.setKindFilter("IPC");
    ASSERT_OK(restored.findChild<QWidget *>("fleetSearchPane")->isHidden());
    restored.setKindFilter("GSS");
    ASSERT_OK(restored.findChild<QWidget *>("fleetSearchPane")->isVisible());
    qInfo() << "PASS embedded IPC and GSS search, UDP loopback, current and checked rows, duplicates, "
               "cancel, restart, device type";
    return true;
}

#include "discovery_model.h"
#include "discovery_presets.h"
} // namespace
int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir tmp;
    if (argc != 2 || !tmp.isValid() || !QDir().mkpath(app.arguments()[1]))
        return 1;
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Discovery");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp.path());
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    if (!tablePolicies(tmp.filePath("table.sqlite")))
        return 5;
    Simulator s;
    if (!s.server.bind(QHostAddress::LocalHost, 0))
        return 2;
    QObject::connect(&s.server, &QUdpSocket::readyRead, &app, [&] { s.read(); });
    for (bool multi : {true, false}) {
        bool passed = false;
        QTimer::singleShot(40, &app, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                passed = exercise(dialog, s, multi, app.arguments()[1]);
                if (!passed)
                    dialog->reject();
            }
        });
        const auto result = discovery::simulate(nullptr, multi, s.server.localPort());
        if (!passed || result != QList<QUrl>{QUrl("http://127.0.0.1:8000/onvif/device_service")})
            return 3;
    }
    for (int policy : {1, 2}) {
        QSettings().setValue("desktop/tablePolicy", policy);
        for (bool batch : {false, true}) {
            bool ok = false;
            QTimer::singleShot(30, &app, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    qFatal("Missing simulated discovery picker");
                auto *table = dialog->findChild<QTableWidget *>("searchResults");
                auto *pick = dialog->findChild<QPushButton *>("searchPick");
                dialog->findChild<QPushButton *>("searchAll")->click();
                if (!waitUntil([&] { return table->rowCount() == 1; }))
                    return dialog->reject();
                dialog->findChild<QPushButton *>("searchStop")->click();
                // Add a second local fixture row without requiring an OS loopback alias.
                table->insertRow(1);
                table->setItem(1, 0, new QTableWidgetItem("127.0.0.2"));
                table->setItem(1, 1, new QTableWidgetItem("http://127.0.0.2:8000/onvif/device_service"));
                table->clearSelection();
                clickCell(table, table->model()->index(0, 0));
                clickCell(table, table->model()->index(1, 0));
                ok = table->isVisible() && pick->isVisible() && pick->isEnabled() &&
                     table->selectionModel()->selectedRows().size() == (batch && policy == 2 ? 2 : 1);
                if (batch && policy == 1)
                    dialog->findChild<QPushButton *>("searchSelectAll")->click();
                if (ok)
                    pick->click();
                else
                    dialog->reject();
            });
            const auto found = discovery::simulate(nullptr, batch, s.server.localPort());
            if (!ok || found.size() != (batch ? 2 : 1) || found.last().host() != "127.0.0.2" ||
                (batch && found.first().host() != "127.0.0.1"))
                return 6;
        }
    }
    QSettings().remove("desktop/tablePolicy");
    QTimer::singleShot(25, &app, [&] {
        if (auto *d = QApplication::activeModalWidget()) {
            d->findChild<QPushButton *>("searchAll")->click();
            d->findChild<QPushButton *>("searchCancel")->click();
        }
    });
    if (!discovery::simulate(nullptr, false, s.server.localPort()).isEmpty())
        return 4;
    spin(100);
    if (!discoveryOptions(s) || !embeddedSearch(s, tmp.filePath("inline.sqlite"), app.arguments()[1]))
        return 6;
    if (!searchPresets(s, app.arguments()[1]))
        return 8;
    if (!modelChecks(s, tmp.filePath("models.sqlite"), app.arguments()[1]))
        return 7;
    qInfo() << "Discovery passed: four templates, one address, invalid, filter, deduplication, select, "
               "cancel, stop";
    return 0;
}
