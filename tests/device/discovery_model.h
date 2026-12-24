// All traffic stays on loopback, including the second source address on Linux.
bool modelChecks(Simulator &s, const QString &dbPath, const QString &out) {
    QSettings().remove("discovery");
    s.silent = false;
    s.extraAddress.clear();
    s.scope = "onvif://www.onvif.org/name/LSP%20Camera";
    QByteArray model = "  48M-Tofu7  ";
    QList<QByteArray> calls;
    int code = 200;
    QTcpServer service;
    service.setProxy(QNetworkProxy::NoProxy);
    ASSERT_OK(service.listen(QHostAddress::LocalHost, 0));
    s.service = QString("http://127.0.0.1:%1/onvif/device_service").arg(service.serverPort());
    QObject::connect(&service, &QTcpServer::newConnection, &service, [&] {
        while (auto *peer = service.nextPendingConnection()) {
            QObject::connect(peer, &QTcpSocket::disconnected, peer, &QObject::deleteLater);
            QObject::connect(peer, &QTcpSocket::readyRead, &service, [&, peer] {
                auto data = peer->property("body").toByteArray() + peer->readAll();
                peer->setProperty("body", data);
                if (!data.contains(":Envelope>") || !data.contains("</") ||
                    !data.trimmed().endsWith(":Envelope>"))
                    return;
                calls << data;
                if (!code)
                    return;
                const QByteArray body =
                    QByteArray(
                        "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\"><s:Body>"
                        "<d:GetDeviceInformationResponse xmlns:d=\"http://www.onvif.org/ver10/device/wsdl\">"
                        "<d:Manufacturer>Lab</d:Manufacturer><d:Model>") +
                    model + "</d:Model></d:GetDeviceInformationResponse></s:Body></s:Envelope>";
                const QByteArray extra =
                    code == 302 ? "Location: " + s.service.toLatin1() + "\r\n" : QByteArray{};
                peer->write("HTTP/1.1 " + QByteArray::number(code) + " Reply\r\n" + extra +
                            "Content-Type: application/soap+xml\r\nConnection: close\r\nContent-Length: " +
                            QByteArray::number(body.size()) + "\r\n\r\n" + body);
                peer->disconnectFromHost();
            });
        }
    });
    Store store(dbPath);
    Fleet fleet(store, s.server.localPort());
    fleet.setKindFilter("IPC");
    fleet.resize(1240, 815);
    fleet.show();
    spin(60);
    auto *pane = fleet.findChild<QWidget *>("fleetSearchPane");
    auto *rows = pane->findChild<QTableWidget *>("searchResults");
    auto *ip = pane->findChild<QLineEdit *>("searchDeviceIP");
    auto *nic = pane->findChild<QComboBox *>("searchLocalIP");
    auto *classify = pane->findChild<QCheckBox *>("searchClassify");
    auto btn = [&](QString name) { return pane->findChild<QPushButton *>("search" + name); };
    auto stop = [&] {
        if (btn("Stop")->isEnabled())
            btn("Stop")->click();
    };
    auto search = [&] {
        ip->setText("127.0.0.1");
        btn("One")->click();
    };
    auto text = [&] { return rows->rowCount() ? rows->item(0, 5)->text() : QString{}; };
    ASSERT_OK(nic && classify && classify->isVisible() && !classify->isChecked() &&
              !btn("ReadModel")->isEnabled());
    nic->addItem("127.0.0.2", "127.0.0.2");
    nic->setCurrentIndex(1);
    ASSERT_OK(nic->currentData() == "127.0.0.2");
    s.senders.clear();
#ifdef Q_OS_LINUX
    search();
    ASSERT_OK(waitUntil([&] { return rows->rowCount() == 1; }) && s.senders == QStringList{"127.0.0.2"});
    stop();
    auto *delay = pane->findChild<QComboBox *>("searchInterval");
    delay->setCurrentText("100");
    btn("All")->click();
    ASSERT_OK(waitUntil([&] { return s.senders.size() >= 5; }) && s.senders.count("127.0.0.2") == 5);
    stop();
    qInfo() << "PASS UDP fixture single and four discovery packets bound to second loopback source";
#endif
    nic->setCurrentIndex(0);
    search();
    ASSERT_OK(waitUntil([&] { return rows->rowCount() == 1; }) && s.senders.last() == "127.0.0.1");
    stop();
    ASSERT_OK(calls.isEmpty() && text().isEmpty() && btn("ReadModel")->isEnabled());
    classify->click();
    search();
    ASSERT_OK(waitUntil([&] { return calls.size() == 1 && rows->rowCount() == 0; }) &&
              calls[0].contains("GetDeviceInformation") && !calls[0].contains("Username") &&
              !calls[0].contains("Password") && !btn("AddCurrent")->isEnabled());
    stop();
    fleet.setKindFilter("GSS");
    spin(30);
    model = "48m-Tofu7";
    search();
    ASSERT_OK(waitUntil([&] { return calls.size() == 2 && !rows->rowCount(); }));
    stop();
    code = 401;
    search();
    ASSERT_OK(waitUntil([&] { return text() == "需设备账号"; }) &&
              rows->item(0, 0)->checkState() == Qt::Unchecked);
    stop();
    auto identify = [&](bool accept) {
        bool ok = false;
        QTimer step;
        step.setSingleShot(true);
        QObject::connect(&step, &QTimer::timeout, &fleet, [&] {
            auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            auto *user = d->findChild<QLineEdit *>("searchModelUser");
            auto *password = d->findChild<QLineEdit *>("searchModelPassword");
            auto *go = d->findChild<QPushButton *>("searchModelConfirm");
            auto *cancel = d->findChild<QPushButton *>("searchModelCancel");
            if (!user || !password || !go || !cancel || !user->text().isEmpty() ||
                !password->text().isEmpty())
                return d->reject();
            if (!accept) {
                ok = d->grab().save(out + "/identify.png");
                cancel->click();
                return;
            }
            user->setText("fixture-viewer");
            go->click();
            ok = d->isVisible() && password->echoMode() == QLineEdit::Password;
            password->setText("temporary-fixture");
            go->click();
        });
        step.start(40);
        btn("ReadModel")->click();
        return ok;
    };
    ASSERT_OK(identify(false) && calls.size() == 3);
    code = 200;
    model = "  48M-Tofu7  ";
    ASSERT_OK(identify(true) && waitUntil([&] { return text() == "48M-Tofu7"; }));
    ASSERT_OK(calls.size() == 4 && calls.last().contains("fixture-viewer") &&
              calls.last().contains("PasswordDigest") && !calls.last().contains("temporary-fixture") &&
              rows->item(0, 4)->text() == "Lab");
    ASSERT_OK(fleet.grab().save(out + "/identified.png"));
    bool confirmed = false;
    QTimer save;
    save.setSingleShot(true);
    QObject::connect(&save, &QTimer::timeout, &fleet, [&] {
        if (auto *d = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            confirmed = d->text().contains("48M-Tofu7") && d->defaultButton() == d->button(QMessageBox::No);
            d->button(QMessageBox::Yes)->click();
        }
    });
    save.start(45);
    btn("AddCurrent")->click();
    const auto profile = store.profiles().value(0);
    ASSERT_OK(confirmed && profile.model == "48M-Tofu7" && profile.vendor == "Lab" && profile.kind == "GSS" &&
              profile.onvifEndpoint == s.service &&
              !QJsonDocument(profile.toJson()).toJson().contains("fixture-viewer"));
    fleet.setKindFilter("IPC");
    spin(30);
    model = "48m-Tofu7";
    search();
    ASSERT_OK(waitUntil([&] { return text() == "48m-Tofu7"; }) && !calls.last().contains("Username"));
    stop();
    code = 302;
    search();
    ASSERT_OK(waitUntil([&] { return text() == "读取失败"; }) && calls.size() == 6);
    stop();
    code = 200;
    model.clear();
    search();
    ASSERT_OK(waitUntil([&] { return text() == "未返回有效型号"; }));
    stop();
    ip->setText(s.service);
    btn("One")->click();
    spin(100);
    ASSERT_OK(calls.size() == 7 && text().isEmpty());
    code = 0;
    search();
    ASSERT_OK(waitUntil([&] { return calls.size() == 8; }) && text() == "读取中…");
    stop();
    ASSERT_OK(text() == "已停止" && rows->item(0, 0)->checkState() == Qt::Unchecked);
    search();
    ASSERT_OK(waitUntil([&] { return calls.size() == 9; }));
    fleet.findChild<QPushButton *>("fleetToggleSearch")->click();
    ASSERT_OK(!pane->isVisible() && text() == "已停止");
    fleet.findChild<QPushButton *>("fleetToggleSearch")->click();
    ASSERT_OK(btn("ReadModel")->isEnabled());
    qInfo()
        << "PASS ONVIF discovery classification, case-sensitive prefix, wrong page, anonymous, 401, dialog,"
           " single-use credentials, metadata, redirect, missing Model, stop and hide";
    return true;
}
