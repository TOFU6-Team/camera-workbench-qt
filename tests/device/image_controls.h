#pragma once
// Exercise the same widgets, frame encoder and incremental decoder as the
// data channel, capturing every outgoing frame in memory.
bool imageControls(const QString &screens) {
    tofu::Decoder decoder;
    tofu::ProtocolPanel::Session session{"127.0.0.1:8089", 1, 1, 0, false};
    QList<QByteArray> sent;
    tofu::ProtocolPanel page(
        [&] {
            session.fresh = decoder.nextFreshPacket();
            return session;
        },
        [&](int type, const QJsonObject &o) {
            sent << tofu::request(type, o);
            return true;
        });
    decoder.control = [&](int type, const QJsonObject &o) { page.onReport(type, o, decoder.packets); };
    page.resize(345, 650);
    page.show();
    spin();
    auto *read = page.findChild<QPushButton *>("protocolImageRead");
    auto *write = page.findChild<QPushButton *>("protocolImageApply");
    auto *field = page.findChild<QComboBox *>("protocolImageField");
    auto *choice = page.findChild<QComboBox *>("protocolImageValue");
    auto *status = page.findChild<QLabel *>("protocolImageStatus");
    auto *model = page.findChild<QLabel *>("protocolModel");
    auto *info = page.findChild<QLabel *>("protocolImageInfo");
    auto *range = page.findChild<QLabel *>("protocolRange");
    auto *preview = page.findChild<QPlainTextEdit *>("protocolImagePreview");
    CHECK(read && write && field && choice && status && info && range && preview && model);
    CHECK(!write->isEnabled() && read->isEnabled() && sent.isEmpty());
    CHECK(decoder.feed(tofu::request(1, {{"ControlType", "ZoomInfo"}, {"PTZInfoH", 332.5},
                                         {"PTZInfoV", -33.1}, {"CamShowMode", 1}, {"Longitude", "-120.125"},
                                         {"Latitude", 31.123}, {"Height", -9}, {"NorthOffset", -3.1}})));
    for (const auto *value : {"332.5", "-33.1", "黑白", "-120.125", "31.123", "-9.0", "-3.10"})
        CHECK(range->text().contains(value));
    CHECK(decoder.feed(tofu::request(5, {{"ControlType", "ZoomInfo"}, {"ZoomInfoTofu6", 12.5},
                                         {"ImageWidthTofu6", 1920}, {"ImageHeightTofu6", 1080},
                                         {"ZoomInfoTofu6IR", 3}, {"ImageWidthTofu6IR", 640},
                                         {"ImageHeightTofu6IR", 512}, {"VisOrIr", 1},
                                         {"PTZInfoHTofu6", 16.1}, {"PTZInfoVTofu6", -8.2}})));
    for (const auto *value : {"16.1", "-8.2", "12.5×", "1920 × 1080", "3.0×", "640 × 512", "VisOrIr · 1"})
        CHECK(range->text().contains(value));
    CHECK(!range->text().contains("332.5") && sent.isEmpty());
    CHECK(decoder.feed(tofu::request(1, {{"ControlType", "ZoomInfo"}, {"ZoomInfoTofu6IR", -2},
                                         {"ImageWidthTofu6IR", 640.5}, {"VisOrIr", "1"}})));
    CHECK(!range->text().contains("640") && !range->text().contains("12.5") &&
          !range->text().contains("-2") && !range->text().contains("VisOrIr · 1"));
    const auto query = QByteArray::fromHex("EC910500000000");
    QJsonObject report{{"ControlType", "ImageSetting"}, {"Model", 14}, {"PipShow", 2},
                       {"ImageSize", 3}, {"ImageCode", 1}, {"WorkMode", 1}, {"ImageBit", 3000},
                       {"MaxVisFL", "75.3"}, {"MaxIRFL", 50}};
    const auto reply = tofu::request(5, report);
    CHECK(decoder.feed(reply.left(5)));
    read->click();
    CHECK(sent == QList<QByteArray>{query} && !read->isEnabled() && decoder.feed(reply.mid(5)));
    CHECK(!read->isEnabled() && !write->isEnabled());
    CHECK(decoder.feed(reply) && read->isEnabled() && !write->isEnabled());
    for (const auto *value : {"1440P", "H265", "3000", "可见光", "识别", "75.3", "50"})
        CHECK(info->text().contains(value));
    sent.clear();
    auto refresh = [&](const QJsonObject &o) {
        read->click();
        return sent.size() == 1 && sent.takeFirst() == query && decoder.feed(tofu::request(5, o)) &&
               read->isEnabled();
    };
    {
        QTcpServer server;
        CHECK(server.listen(QHostAddress::LocalHost, 0));
        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, server.serverPort());
        CHECK(until([&] { return server.hasPendingConnections() &&
                                client.state() == QAbstractSocket::ConnectedState; }));
        auto *peer = server.nextPendingConnection();
        CHECK(peer);
        auto lenses = [&](const QJsonValue &visible, const QJsonValue &infrared) {
            read->click();
            CHECK(!read->isEnabled() && !info->text().contains("可见光上限") && sent.size() == 1);
            CHECK(client.write(sent.takeFirst()) == query.size());
            CHECK(until([&] { return peer->bytesAvailable() >= query.size(); }) && peer->readAll() == query);
            const auto frame = tofu::request(5, {{"ControlType", "ImageSetting"}, {"MaxVisFL", visible},
                                                 {"MaxIRFL", infrared}});
            for (const auto &chunk : {frame.left(5), frame.mid(5)}) {
                CHECK(!read->isEnabled() && peer->write(chunk) == chunk.size());
                CHECK(until([&] { return client.bytesAvailable() >= chunk.size(); }));
                CHECK(decoder.feed(client.readAll()));
            }
            return read->isEnabled() && !write->isEnabled() && sent.isEmpty() && decoder.complete();
        };
        CHECK(lenses("30x2M+120", "5xU100"));
        CHECK(info->text().contains("30x2M+120（比值 4.0）") && info->text().contains("5xU100（比值 20.0）"));
        // The reply arrives between event-loop iterations. Wait for the scroll
        // area's layout to fit the wrapped lens information before capturing it.
        CHECK(until([&] { return info->isVisible() && info->heightForWidth(info->width()) > 0 &&
                                 info->height() >= info->heightForWidth(info->width()); }));
        CHECK(page.grab().save(QDir(screens).filePath("lens-models.png")));
        CHECK(lenses("20x4M43", "3xS20"));
        CHECK(info->text().contains("20x4M43（比值 2.2）") && info->text().contains("3xS20（比值 6.7）") &&
              !info->text().contains("30x2M+120") && !info->text().contains("5xU100"));
        CHECK(lenses("0x2M+120", "5xU100"));
        CHECK(info->text().contains("可见光上限 —") && info->text().contains("5xU100（比值 20.0）"));
        for (const auto &bad : QList<QPair<QString, QString>>{{"5xU100", "30x2M+120"},
                                                              {"a30x2M+120", "5xS100\n"},
                                                              {"30x2M++120", "00xU100"},
                                                              {"4294967296x2M120", "5xU4294967296"},
                                                              {QString(33, '1') + "x2M3", "5xX100"}}) {
            CHECK(lenses(bad.first, bad.second));
            CHECK(info->text().endsWith("可见光上限 — · 红外上限 —"));
        }
        CHECK(lenses("75.3", 50) && info->text().endsWith("可见光上限 75.3 · 红外上限 50"));
        CHECK(lenses("30x2M+120", "5xU100"));
        CHECK(refresh({{"ControlType", "ImageSetting"}, {"ImageCode", 1}}) &&
              info->text().endsWith("可见光上限 — · 红外上限 —") && !write->isEnabled());
        qInfo() << "PASS loopback lens identifiers, ratios, invalid values and stale field clearing";
    }
    auto respond = [&](bool yes, std::function<void()> before = {}) {
        QTimer::singleShot(15, &page, [=] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            if (before)
                before();
            box->button(yes ? QMessageBox::Yes : QMessageBox::Cancel)->click();
        });
    };
    session.admin = true;
    CHECK(refresh(report) && model->text().contains("无人机"));
    read->click();
    CHECK(!write->isEnabled() && !info->text().contains("1440P") && !model->text().contains("无人机"));
    spin(3300);
    CHECK(read->isEnabled() && status->text().contains("超时") && !write->isEnabled() &&
          info->text().contains("上次回报") && model->text().contains("未核实"));
    CHECK(sent.size() == 1 && sent.takeFirst() == query);
    CHECK(refresh(report) && model->text().contains("无人机") && info->text().contains("1440P"));
    choice->setCurrentIndex(2);
    CHECK(!write->isEnabled());
    choice->setCurrentIndex(4);
    const auto pip = tofu::request(7, {{"ControlType", "PipShowSetting"}, {"PipShow", 16}});
    CHECK(write->isEnabled() && preview->toPlainText().endsWith(QString::fromLatin1(pip.toHex(' ').toUpper())));
    respond(false);
    write->click();
    CHECK(sent.isEmpty());
    respond(true, [&] { ++session.authorization; });
    write->click();
    CHECK(sent.isEmpty() && !write->isEnabled() && refresh(report));
    respond(true, [&] { session.endpoint = "127.0.0.2:8089"; });
    write->click();
    CHECK(sent.isEmpty() && !write->isEnabled());
    session.endpoint = "127.0.0.1:8089";
    CHECK(refresh(report));
    respond(true);
    write->click();
    CHECK(sent.size() == 1 && sent.takeFirst() == pip && !write->isEnabled());
    page.onAck(0);
    CHECK(!status->text().contains("一致"));
    CHECK(refresh({{"ControlType", "ImageSetting"}, {"Model", 14}}) &&
          status->text().contains("上次写入字段") && !write->isEnabled());
    field->setCurrentIndex(1);
    CHECK(!write->isEnabled()); // A valid model cannot confirm the pending picture-in-picture change.
    field->setCurrentIndex(0);
    choice->setCurrentIndex(4);
    report["PipShow"] = 4;
    CHECK(refresh(report) && status->text().contains("一致") && !write->isEnabled());
    field->setCurrentIndex(1);
    choice->setCurrentIndex(4);
    CHECK(!write->isEnabled()); // Model=14 means infrared + category 4.
    choice->setCurrentIndex(6);
    CHECK(write->isEnabled());
    spin();
    CHECK(page.grab().save(QDir(screens).filePath("device-image.png")));
    respond(true);
    write->click();
    CHECK(sent.size() == 1 &&
          sent.takeFirst() == tofu::request(8, {{"ControlType", "ModelSetting"}, {"Model", 6}}));
    CHECK(refresh({{"ControlType", "ImageSetting"}, {"Model", "16"}, {"PipShow", 4}}) &&
          status->text().contains("上次写入字段") && !write->isEnabled());
    CHECK(refresh({{"ControlType", "ImageSetting"}, {"Model", 17}, {"PipShow", 4}}) &&
          status->text().contains("上次写入字段") && !write->isEnabled()); // Known band, unknown class.
    report["Model"] = 16;
    CHECK(refresh(report) && status->text().contains("一致") && !write->isEnabled());
    choice->setCurrentIndex(0);
    CHECK(write->isEnabled());
    respond(true);
    write->click();
    CHECK(sent.size() == 1 &&
          sent.takeFirst() == tofu::request(8, {{"ControlType", "ModelSetting"}, {"Model", 0}}));
    CHECK(refresh(report) && status->text().contains("不同"));
    choice->setCurrentIndex(7);
    CHECK(!write->isEnabled() && preview->toPlainText().contains("\"Model\":7"));
    field->setCurrentIndex(2);
    choice->setCurrentIndex(1);
    CHECK(!write->isEnabled() && preview->toPlainText().contains("DigitalZoomSetting"));
    field->setCurrentIndex(0);
    CHECK(write->isEnabled() && decoder.feed(reply) && !write->isEnabled());
    report["Error"] = 1;
    CHECK(refresh(report) && !write->isEnabled() && status->text().contains("失败"));
    for (const auto &invalid : QList<QJsonObject>{{{"ControlType", "ImageSetting"}},
                                                 {{"ControlType", "ImageSetting"}, {"PipShow", 16}},
                                                 {{"ControlType", "ImageSetting"}, {"Model", 20}},
                                                 {{"ControlType", "ImageSetting"}, {"Model", "14"}}}) {
        CHECK(refresh(invalid) && !write->isEnabled() && status->text().contains("未取得有效") &&
              !status->text().contains("30 秒") && sent.isEmpty());
    }
    CHECK(refresh({{"ControlType", "ImageSetting"}, {"ImageCode", 1}}) &&
          info->text().contains("H265") && status->text().contains("仅显示") && !write->isEnabled());
    read->click();
    page.hide();
    CHECK(decoder.feed(reply) && !write->isEnabled() && sent.size() == 1 && sent.takeFirst() == query);
    page.show();
    auto *vis = page.findChild<QLineEdit *>("protocolVis");
    auto *ir = page.findChild<QLineEdit *>("protocolIR");
    auto *set = page.findChild<QPushButton *>("protocolWrite");
    auto *get = page.findChild<QPushButton *>("protocolRead");
    CHECK(vis && ir && set && get);
    vis->setText(".5");
    ir->setText("10.");
    respond(true);
    set->click();
    CHECK(sent.size() == 1 && sent.takeFirst() == tofu::request(
              0x21, {{"ControlType", "SetMinFocalLength"}, {"MinVisFL", 0.5}, {"MinIRFL", 10}}));
    get->click();
    CHECK(sent.size() == 1 && sent.takeFirst() == QByteArray::fromHex("ec912200000000"));
    CHECK(decoder.feed(tofu::request(0x22, {{"ControlType", "GetMinFocalLength"}, {"Error", 1}})));
    CHECK(vis->text() == ".5" && ir->text() == "10." && sent.isEmpty());
    qInfo() << "PASS image settings, readback, previews, device/permission changes, focal input and telemetry";
    return true;
}
