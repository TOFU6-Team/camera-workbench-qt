#pragma once
// Exercise the widgets, the real TCP parser and a loopback-only peer.
// No implicit dependency on a user's address, saved session or device.
int checkTransmission() {
    tofu::Decoder bad;
    VERIFY(!bad.feed(QByteArray::fromHex("ec911200000003")) && !bad.error.isEmpty());
    QTcpServer server;
    VERIFY(server.listen(QHostAddress::LocalHost, 0));
    TofuPage page;
    page.resize(1210, 760);
    page.show();
    const QString ip = "127.0.0.1";
    page.connectDevice(ip, server.serverPort());
    VERIFY(until([&] { return server.hasPendingConnections(); }));
    auto *peer = server.nextPendingConnection();
    wait(560);
    peer->readAll();
    const auto button = [&](const char *id) { return page.findChild<QPushButton *>(id); };
    const auto field = [&](const char *id) { return page.findChild<QLineEdit *>(id); };
    const auto label = [&](const char *id) { return page.findChild<QLabel *>(id); };
    page.showTransmission(0, "f f 01 00 51 00 00 52");
    auto *input = field("protocolInput");
    auto *route = page.findChild<QComboBox *>("protocolRoute");
    auto *preview = page.findChild<QPlainTextEdit *>("protocolPreview");
    auto *pulse = page.findChild<QCheckBox *>("protocolHeartbeat");
    auto *send = button("protocolSend");
    auto *query = button("protocolRead");
    auto *apply = button("protocolWrite");
    auto *vis = field("protocolVis"), *ir = field("protocolIR");
    auto *out = label("protocolFocal"), *status = label("protocolStatus");
    auto *ack = label("protocolAck"), *range = label("protocolRange");
    VERIFY(input && route && preview && pulse && send && query && apply && vis && ir && out && status &&
           ack && range);
    VERIFY(send->isVisible() && preview->toPlainText().contains("FF010051000052"));
    auto *cycles = page.findChild<QSpinBox *>("protocolCycles");
    auto *interval = page.findChild<QSpinBox *>("protocolInterval");
    auto *history = page.findChild<QPlainTextEdit *>("protocolHistory");
    auto *hideZoom = page.findChild<QCheckBox *>("protocolHideZoom");
    auto *clear = button("protocolClearLog");
    VERIFY(cycles && interval && history && history->isReadOnly() && history->maximumBlockCount() == 200 &&
           hideZoom && hideZoom->isChecked() && clear);
    cycles->setValue(2);
    interval->setValue(1);
    VERIFY(interval->value() == 100);
    button("protocolLocal")->click();
    VERIFY(until([&] { return status->text().contains("2 / 2"); }) && !peer->bytesAvailable());
    VERIFY(history->toPlainText().count("本机回读  PELCO_D") == 2 &&
           history->toPlainText().contains("7 B  FF 01 00 51 00 00 52"));
    button("protocolLocal")->click();
    VERIFY(button("protocolLocal")->text().contains("停止"));
    button("protocolLocal")->click();
    VERIFY(status->text().contains("已停止"));
    clear->click();
    VERIFY(history->toPlainText().isEmpty() && !input->text().isEmpty());
    button("protocolLocal")->click();
    button("protocolStop")->click();
    wait(139);
    VERIFY(status->text().contains("已停止") && !peer->bytesAvailable());
    page.setBandSession("127.0.0.2", true);
    query->click();
    VERIFY(out->text().contains("联动"));
    page.setBandSession(ip, true);
    send->click();
    VERIFY(status->text().contains("管理员"));
    page.setTransmissionPermission([] { return true; });
    input->setText("0?4");
    VERIFY(!preview->toPlainText().contains("SerialControl"));
    for (const auto &invalid : {"abc", "ff010051000053", "ff010000000001", "81090447ff81090447ff"}) {
        input->setText(invalid);
        send->click();
        VERIFY(status->text().contains("单条查询"));
    }
    auto respond = [&](bool yes, bool revoke = false) {
        QTimer::singleShot(12, &page, [&, yes, revoke] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            if (revoke)
                page.setBandSession(ip, false);
            box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
        });
    };
    button("protocolExample")->click();
    respond(false);
    send->click();
    respond(true, true);
    send->click();
    page.setBandSession(ip, true);
    wait(28);
    VERIFY(!peer->bytesAvailable());
    auto expect = [&](QByteArray data) {
        return until([&] { return peer->bytesAvailable() >= data.size(); }) && peer->readAll() == data;
    };
    for (int i = 0; i < 3; ++i) {
        route->setCurrentIndex(i);
        button("protocolExample")->click();
        const auto name = QStringList{"PELCO_D", "VISCA", "VISCAIR"}[i];
        const QJsonObject bytes{{"Lens", i ? 5 : 7}, {"Data", i ? "81090447FF" : "FF010051000052"}};
        const auto expected =
            tofu::request(3, {{"ControlType", "SerialControl"}, {"SerialType", name}, {"SerialData", bytes}});
        VERIFY(preview->toPlainText().endsWith(QString::fromLatin1(expected.toHex(' ').toUpper())));
        respond(true);
        send->click();
        VERIFY(expect(expected) && history->toPlainText().contains("已发送  " + name + " ·"));
        peer->write(expected);
        VERIFY(until([&] { return history->toPlainText().contains("收到报文  " + name + " ·"); }));
    }
    peer->write(tofu::request(3, {{"ControlType", "SerialControl"}, {"SerialType", "VISCA"},
                                   {"SerialData", QJsonObject{{"Lens", 2}, {"Data", "DD"}}},
                                   {"private", "never-log-this"}}));
    VERIFY(until([&]{return history->toPlainText().contains("串口数据无效");}));
    VERIFY(!history->toPlainText().contains("never-log-this"));
    input->setText("81 01 04 47 FF");
    send->click();
    VERIFY(status->text().contains("单条查询"));
    input->setText("81 09 04 47 FF 81 09 04 47 FF");
    send->click();
    VERIFY(status->text().contains("单条查询"));
    button("protocolExample")->click();
    auto *model = label("protocolModel");
    VERIFY(model);
    for (const auto &pair : QList<QPair<int, QString>>{{2, "人车"},
                                                       {3, "船舶"},
                                                       {4, "无人机"},
                                                       {5, "飞机和直升机"},
                                                       {6, "鸟类"},
                                                       {17, "类别未标明"},
                                                       {14, "红外 / 无人机"}}) {
        peer->write(tofu::request(5, {{"ControlType", "ImageSetting"}, {"Model", pair.first}}));
        VERIFY(until([&] { return model->text().contains(pair.second); }));
    }
    peer->write(tofu::request(1, {{"ControlType", "ImageSetting"}, {"Model", "14"}}));
    VERIFY(until([&] { return model->text().contains("未收到"); }));
    peer->write(tofu::request(5, {{"ControlType", "ImageSetting"}, {"Model", 14}}));
    VERIFY(until([&] { return model->text().contains("红外 / 无人机"); }));
    pulse->click();
    VERIFY(pulse->isChecked());
    peer->write(QByteArray::fromHex("ec9111000000028000ec91120000"));
    wait(14);
    peer->write(QByteArray::fromHex("00020002"));
    VERIFY(until([&] { return ack->text().contains("内容错误"); }));
    for (const auto code : {1, 0x100, 0}) {
        auto frame = QByteArray::fromHex("ec9112000000020000");
        qToBigEndian<quint16>(quint16(code), frame.data() + 7);
        peer->write(frame);
        VERIFY(until([&] { return ack->text().contains(QString("ACK %1 ").arg(code)); }));
    }
    VERIFY(history->toPlainText().contains("ACK 2 ") && history->toPlainText().contains("ACK 256 "));
    peer->write(tofu::request(1, {{"ControlType", "ZoomInfo"}, {"LaserRange", -5}}));
    wait(20);
    VERIFY(!range->text().contains("-5") && !history->toPlainText().contains("ZoomInfo"));
    hideZoom->click();
    peer->write(tofu::request(
        5, {{"ControlType", "ZoomInfo"}, {"LaserRange", 123.45}, {"ZoomInfo", 3}, {"ZoomInfoIR", 5.5}}));
    VERIFY(until([&] { return range->text().contains("123.5") && range->text().contains("5.5"); }));
    VERIFY(history->toPlainText().contains("LaserRange 123.5"));
    hideZoom->click();
    apply->click();
    VERIFY(out->text().contains("至少"));
    vis->setText("3.55");
    apply->click();
    VERIFY(out->text().contains("非负"));
    vis->setText("3.5");
    respond(true);
    apply->click();
    VERIFY(expect(tofu::request(0x21, {{"ControlType", "SetMinFocalLength"}, {"MinVisFL", 3.5}})));
    const QJsonObject result{{"ControlType", "GetMinFocalLength"}, {"MinVisFL", 3.5}, {"MinIRFL", 6}};
    const auto reply = tofu::request(0x22, result);
    const auto ask = QByteArray::fromHex("ec912200000000");
    peer->write(reply.left(5));
    wait(35);
    query->click();
    VERIFY(expect(ask) && !apply->isEnabled() && vis->isReadOnly());
    peer->write(reply.mid(5) + tofu::request(1, result) + tofu::request(0x22, {{"ControlType", "Other"}}));
    wait(36);
    VERIFY(!query->isEnabled() && ir->text().isEmpty());
    peer->write(reply);
    VERIFY(until([&] { return query->isEnabled() && out->text().contains("一致") && ir->text() == "6.0"; }));
    const auto folder = qEnvironmentVariable("TOFU6_FENCE_CAPTURE");
    if (!folder.isEmpty())
        VERIFY(QDir().mkpath(folder) && page.grab().save(QDir(folder).filePath("protocol-2036.png")));
    query->click();
    VERIFY(expect(ask));
    peer->write(tofu::request(0x22, {{"ControlType", "GetMinFocalLength"}, {"MinIRFL", "1.0"}}));
    VERIFY(until([&] { return out->text().contains("格式无效"); }) && ir->text() == "6.0");
    query->click();
    VERIFY(expect(ask));
    peer->write(
        tofu::request(0x22, {{"ControlType", "GetMinFocalLength"}, {"MinIRFL", ""}, {"MinVisFL", 9}}));
    VERIFY(until([&] { return out->text().contains("不同"); }) && ir->text().isEmpty() &&
           vis->text() == "9.0");
    // The 3 s request timer and a separate coarse single-shot can fire in
    // either order on Windows. Wait for the actual timeout transition.
    QElapsedTimer timeout;
    timeout.start();
    query->click();
    VERIFY(!query->isEnabled() && expect(ask));
    while (!query->isEnabled() && timeout.elapsed() < 4500)
        wait(20);
    VERIFY(timeout.elapsed() >= 2700 && out->text().contains("超时") && query->isEnabled());
    peer->write(reply);
    wait(40);
    VERIFY(vis->text() == "9.0");
    // The timeout above can end on either side of the first 5 s heartbeat.
    // Verify it before issuing a new request so TCP cannot coalesce both
    // frames into the same read on a slower runner.
    VERIFY(expect(tofu::request(17)));
    query->click();
    VERIFY(expect(ask));
    page.showShieldControls();
    peer->write(reply);
    wait(35);
    VERIFY(vis->text() == "9.0" && query->isEnabled());
    page.showTransmission(1, "81 09 04 47 FF");
    VERIFY(until([&] { return range->text().contains("过期"); }));
    wait(6100);
    VERIFY(peer->state() == QAbstractSocket::ConnectedState && expect(tofu::request(17)));
    page.setBandSession(ip, false);
    VERIFY(vis->text().isEmpty() && !pulse->isChecked() && !ack->text().contains("ACK") &&
           history->toPlainText().isEmpty());
    page.stopAll();
    qInfo() << "PASS TJSON: three serial routes, permission loss, ACK, range expiry, focal errors, readback, "
               "stale replies, 5s heartbeat and idle connection";
    return 0;
}
