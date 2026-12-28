#pragma once

// Optional, read-only cross-check of two captured directories. Serialize the
// class-bearing reconstruction independently of the TVMS labels being compared.
int checkTvmsTxt(const QString &original, const QString &rebuilt) {
    VERIFY(!original.isEmpty() && !rebuilt.isEmpty() && QDir(original).exists() && QDir(rebuilt).exists());
    const auto reference = tofu::openFolder(original);
    const auto captured = tofu::openFolder(rebuilt);
    const QDir source(original);
    const auto files = QDir::Files | QDir::NoSymLinks;
    VERIFY(!reference.isEmpty() && reference.size() == captured.size() &&
           source.entryList({"*.txt"}, files).size() == reference.size());
    QSet<QString> seen;
    for (qsizetype i = 0; i < reference.size(); ++i) {
        const auto &a = reference[i];
        const auto &b = captured[i];
        VERIFY(!a.id.isEmpty() && a.id == b.id && !seen.contains(a.id));
        seen.insert(a.id);
        VERIFY(a.hasInfo && b.hasInfo && a.note.isEmpty() && b.note.isEmpty() && a.size == b.size &&
               !a.targets.isEmpty() && a.targets.size() == b.targets.size());
        for (qsizetype j = 0; j < a.targets.size(); ++j)
            VERIFY(a.targets[j].label == -1 && b.targets[j].label >= 0 &&
                   a.targets[j].bounds == b.targets[j].bounds);
        const auto names = source.entryList({a.id + "_*.txt"}, files);
        VERIFY(names.size() == 1);
        const auto expected = read(source.filePath(names.first()));
        VERIFY(!expected.isEmpty() && tofu::annotations(b, tofu::TxtFormat::TvmsCoordinates) == expected);
        const auto bytes = read(a.path);
        VERIFY(!bytes.isEmpty() && bytes == read(b.path));
    }
    qInfo() << "PASS TVMS TXT exact bytes and identical JPEGs, frames:" << reference.size();
    return 0;
}

// Called from buttons.cpp with temporary QSettings. Only the synthetic JSON
// stream uses TCP. The parent login is observed as a signal, never emulated as a credential.
int checkPairedEntry() {
    const QString host = "127.0.0.1";
    auto capture = [](QWidget *widget, const QString &name) {
        const auto folder = qEnvironmentVariable("TOFU6_FENCE_CAPTURE");
        return folder.isEmpty() ||
               (QDir().mkpath(folder) && widget->grab().save(QDir(folder).filePath(name + ".png")));
    };
    QSettings prefs;
    prefs.setValue("tofu/serverJsonPort", 0);
    prefs.setValue("tofu/serverAIPort", 66000);
    TofuPage page;
    page.resize(1200, 720);
    page.show();
    wait(30);
    auto *entry = page.findChild<QPushButton *>("tofuPair");
    auto *state = page.findChild<QLabel *>("tofuConnectionState");
    auto *note = page.findChild<QLabel *>("tofuConnectionNote");
    auto *data = page.findChild<QSpinBox *>("tofuPort");
    VERIFY(entry && entry->isVisible() && entry->isEnabled() && note && state && state->isVisible());
    VERIFY(data && data->value() == 8089 && state->text().contains("AI 8888 · 未绑定"));
    entry->click();
    VERIFY(note->text().contains("未接入控制服务") && !page.connectedPort());
    page.setHost(host);
    page.setControlPort(18088);
    page.setPort(18089);
    VERIFY(prefs.value("tofu/serverJsonPort").toInt() == 0 &&
           prefs.value("tofu/serverAIPort").toInt() == 66000);
    int requests = 0;
    QString ip;
    int requestedControl = 0, requestedData = 0;
    QObject::connect(&page, &TofuPage::pairedConnectionRequested, &page,
                     [&](const QString &address, int control, int port) {
                         ++requests;
                         ip = address;
                         requestedControl = control;
                         requestedData = port;
                     });
    enum Action { Cancel, ReturnKey, Stale, Accept };
    auto edit = [&](Action action) {
        bool success = false;
        QObject scope;
        QTimer::singleShot(60, &scope, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *address = dialog->findChild<QLineEdit *>("tofuPairHost");
            auto *control = dialog->findChild<QSpinBox *>("tofuPairControl");
            auto *json = dialog->findChild<QSpinBox *>("tofuPairData");
            auto *submit = dialog->findChild<QPushButton *>("tofuPairApply");
            auto *cancel = dialog->findChild<QPushButton *>("tofuPairCancel");
            auto *error = dialog->findChild<QLabel *>("tofuPairError");
            if (!address || address->text() != host || !control || control->value() != 18088 || !json ||
                json->value() != 18089 || !submit || !cancel || !error || !submit->isVisible() ||
                !cancel->isVisible())
                return dialog->reject();
            qInfo() << "48M default buttons, apply" << submit->isDefault() << "cancel" << cancel->isDefault();
            if (submit->isDefault() || submit->autoDefault() || !cancel->isDefault())
                return dialog->reject();
            if (action == ReturnKey) {
                control->setValue(11111);
                address->setFocus();
                QKeyEvent key(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(address, &key);
                success = !dialog->isVisible() && dialog->result() == QDialog::Rejected;
                if (dialog->isVisible())
                    dialog->reject();
                return;
            }
            if (action == Cancel) {
                control->setValue(11111);
                cancel->click();
                success = !dialog->isVisible() && dialog->result() == QDialog::Rejected;
                return;
            }
            if (!capture(dialog, "paired-setup"))
                return dialog->reject();
            address->setText("127.0.0.999");
            submit->click();
            if (!dialog->isVisible() || error->text().isEmpty() || requests)
                return dialog->reject();
            address->setText("127.000.000.001");
            control->setValue(19088);
            json->setValue(19088);
            submit->click();
            if (!dialog->isVisible() || !error->text().contains("相同") || requests)
                return dialog->reject();
            json->setValue(19089);
            if (action == Stale)
                page.setControlPort(20088);
            submit->click();
            success = !dialog->isVisible() && dialog->result() == QDialog::Accepted;
            if (dialog->isVisible())
                dialog->reject();
        });
        entry->click();
        return success;
    };
    VERIFY(edit(Cancel) && !requests && state->text().contains("AI 18088"));
    VERIFY(edit(ReturnKey) && !requests && state->text().contains("AI 18088") &&
           prefs.value("tofu/serverAIPort").toInt() == 66000 &&
           prefs.value("tofu/serverJsonPort").toInt() == 0);
    VERIFY(edit(Stale) && !requests && note->text().contains("目标已变化"));
    page.setControlPort(18088);
    VERIFY(edit(Accept) && requests == 1 && ip == host && requestedControl == 19088 &&
           requestedData == 19089);
    VERIFY(!page.connectedPort() && state->text().contains("AI 19088 · 未绑定") && data->value() == 19089);
    VERIFY(page.matchesPairRequest(host, 19088, 19089) &&
           !page.matchesPairRequest("127.0.0.2", 19088, 19089) &&
           !page.matchesPairRequest(host, 19087, 19089) && !page.matchesPairRequest(host, 19088, 19090));
    page.pairedConnectionResult(host, 19088, 19089, "取消模拟");
    page.pairedConnectionResult("127.0.0.2", 19088, 19089, "错误地址");
    page.pairedConnectionResult(host, 19080, 19089, "错误控制口");
    page.pairedConnectionResult(host, 19088, 19081, "错误数据口");
    VERIFY(note->text() == "取消模拟");
    page.pairedConnectionResult(host, 19088, 19089, "登录模拟未通过");
    VERIFY(note->text() == "登录模拟未通过");
    {
        TofuPage again;
        VERIFY(again.currentHost() == host && !again.connectedPort());
        VERIFY(again.findChild<QSpinBox *>("tofuPort")->value() == 19089 &&
               again.findChild<QLabel *>("tofuConnectionState")->text().contains("AI 19088"));
    }
    data->stepUp();
    VERIFY(prefs.value("tofu/serverJsonPort").toInt() == 19090);
    QTcpServer server;
    VERIFY(server.listen(QHostAddress::LocalHost, 0));
    page.connectDevice(host, server.serverPort());
    VERIFY(until([&] { return server.hasPendingConnections() && state->text().contains("已连接"); }));
    auto *peer = server.nextPendingConnection();
    VERIFY(!entry->isEnabled() && state->text().contains("未绑定"));
    VERIFY(!page.matchesPairRequest(host, 19088, server.serverPort()));
    VERIFY(prefs.value("tofu/serverJsonPort").toInt() == 19090);
    QImage sample(240, 160, QImage::Format_RGB32);
    sample.fill(Qt::darkCyan);
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    VERIFY(buffer.open(QIODevice::WriteOnly) && sample.save(&buffer, "JPEG"));
    peer->write(picture(jpeg, 408));
    VERIFY(until([&] { return page.hasPreview() && state->text().contains("已接收"); }));
    VERIFY(state->text().contains("未绑定") && state->text().contains("模式 —"));
    page.setBandSession("127.0.0.2", true);
    VERIFY(state->text().contains("未绑定"));
    page.setBandSession(host, true);
    VERIFY(state->text().contains("AI 19088 · 已认证"));
    auto *mode = page.findChild<QComboBox *>("tofuMode");
    VERIFY(mode && mode->currentIndex() == -1);
    page.controlReading("127.0.0.2", 0x0B09, QByteArray::fromHex("0002"));
    page.controlReading(host, 0x0B09, QByteArray::fromHex("0102"));
    page.controlReading(host, 0x0B09, QByteArray::fromHex("00"));
    VERIFY(mode->currentIndex() == -1);
    page.controlReading(host, 0x0B09, QByteArray::fromHex("0002"));
    VERIFY(mode->currentIndex() == 1 && mode->toolTip().contains("AI 控制"));
    page.setBandSession(host, false);
    VERIFY(mode->currentIndex() == -1);
    page.setBandSession(host, true);
    page.controlReading(host, 0x0B09, QByteArray::fromHex("0000"));
    VERIFY(mode->currentIndex() == 0);
    page.controlReading(host, 0x0B09, QByteArray::fromHex("0003"));
    VERIFY(mode->currentIndex() == -1);
    const auto handshake = tofu::request(5) + tofu::request(12) + tofu::request(14);
    VERIFY(until([&] { return peer->bytesAvailable() >= handshake.size(); }) && peer->readAll() == handshake);
    peer->write(tofu::request(5, {{"ControlType", "ImageSetting"}, {"WorkMode", 1}}));
    VERIFY(until([&] { return mode->currentIndex() == 1; }));
    page.controlReading(host, 0x0B09, QByteArray::fromHex("0000"));
    VERIFY(mode->currentIndex() == 1 && mode->toolTip().contains("JSON 数据"));
    auto *area = page.findChild<QCheckBox *>("tofuAreaOnFrame");
    auto *tabs = page.findChild<QTabWidget *>("tofuPages");
    VERIFY(area && tabs && area->isVisible() && area->isEnabled() && !area->isChecked());
    page.activateWindow();
    wait(20);
    area->click();
    VERIFY(area->isChecked());
    const auto readArea = QByteArray::fromHex("ec910e00000000");
    peer->write(picture(jpeg, 409) + picture(jpeg, 410));
    VERIFY(until([&] { return peer->bytesAvailable() >= 14; }) && peer->readAll() == readArea + readArea);
    tabs->setCurrentIndex(2);
    peer->write(picture(jpeg, 411));
    wait(75);
    VERIFY(!peer->bytesAvailable());
    tabs->setCurrentIndex(0);
    area->click();
    peer->write(picture(jpeg, 412));
    wait(75);
    VERIFY(!peer->bytesAvailable());
    qInfo() << "PASS control-mode readback, data-mode precedence, per-image area reads and background "
               "suppression";
    VERIFY(capture(&page, "paired-bound"));
    QTemporaryDir log;
    VERIFY(log.isValid());
    const QDir archive(log.path());
    auto *save = page.findChild<QCheckBox *>("tofuAutoSave");
    VERIFY(save && save->isVisible() && !save->isChecked());
    auto startSaving = [&] {
        QTimer::singleShot(60, &page, [&] {
            if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                dialog->setDirectory(log.path());
                QMetaObject::invokeMethod(dialog, "accept");
                if (dialog->isVisible())
                    dialog->reject();
            }
        });
        save->click();
    };
    startSaving();
    VERIFY(save->isChecked());
    auto result = [](int id) {
        QJsonObject obj =
            QJsonDocument::fromJson(
                R"({"ControlType":"AIInfo","ObjectCount":1,"Object":{"01":{"Class":7,"Track":1,"Points":{"Left":10,"Top":11,"Right":30,"Bottom":32}}}})")
                .object();
        obj["Index"] = id;
        return tofu::request(5, obj);
    };
    auto list = [&](const QString &pattern) { return archive.entryList({pattern}, QDir::Files); };
    peer->write(result(500));
    VERIFY(until([&] { return list("500_*.txt").size() == 1; }));
    const auto first = archive.filePath(list("500_*.txt").first());
    const auto label = read(first);
    VERIFY(label.contains("_left=10_top=11_right=30_bottom=32") && label.contains("class=7") &&
           list("*.jpg").isEmpty() && note->text().contains("已保存识别记录"));
    VERIFY(capture(&page, "paired-target-only"));
    peer->write(result(500) + picture(jpeg, 500));
    VERIFY(until([&] { return list("500_*.jpg").size() == 1; }));
    VERIFY(list("500_*.txt").size() == 1 && read(first.chopped(4) + ".jpg") == jpeg && read(first) == label);
    const auto reloaded = tofu::openFolder(log.path());
    VERIFY(reloaded.size() == 1 && reloaded.constFirst().targets.size() == 1 &&
           reloaded.constFirst().id == "500");
    peer->write(result(501));
    VERIFY(until([&] { return list("501_*.txt").size() == 1; }));
    const QString conflict = archive.filePath(list("501_*.txt").first());
    QFile changed(conflict);
    VERIFY(changed.open(QIODevice::WriteOnly) && changed.write("known") == 5);
    changed.close();
    peer->write(picture(jpeg, 501));
    VERIFY(until([&] { return list("501_*.jpg").size() == 1; }));
    VERIFY(list("501_*.txt").size() == 2 && read(conflict) == "known" &&
           read(archive.filePath(list("501_*.jpg").first()).chopped(4) + ".txt") == label);
    peer->write(result(502) + picture(jpeg, 503));
    VERIFY(until([&] { return list("502_*.txt").size() == 1 && list("503_*.jpg").size() == 1; }));
    // A later recording may reuse an ID. A name mismatch must not attach an unrelated detection.
    VERIFY(tofu::writeFile(archive.filePath("502_other.jpg"), jpeg));
    const auto isolated = tofu::openFolder(log.path());
    bool unannotated = false;
    for (const auto &frame : isolated)
        if (frame.id == "502")
            unannotated = !frame.hasInfo && frame.targets.isEmpty();
    VERIFY(unannotated);
    {
        QTemporaryDir original;
        VERIFY(original.isValid());
        // V2.7 timestamps the JPEG and the AI report independently.
        VERIFY(tofu::writeFile(original.filePath("100_2026-12-28-09-24-19-879.jpg"), jpeg));
        VERIFY(tofu::writeFile(original.filePath("100_2026-12-28-09-24-19-852.txt"),
                               "index=0  _left=10 _top=11_right=30_bottom=32 \n"));
        VERIFY(tofu::writeFile(original.filePath("101_one.jpg"), jpeg));
        VERIFY(tofu::writeFile(original.filePath("101_one.txt"),
                               "index=0  _left=10 \t_top=11 _right=30 _bottom=32 class=7\r\n"
                               "index=1  _left=10\n_top=11_right=30_bottom=32\n"
                               "index=2  _left=10 _top=11_right=999999_bottom=32\n"));
        const auto imported = tofu::openFolder(original.path());
        VERIFY(imported.size() == 2 && imported[0].id == "100" && imported[1].id == "101");
        for (const auto &frame : imported)
            VERIFY(frame.hasInfo && frame.targets.size() == 1 &&
                   frame.targets.first().bounds == QRect(10, 11, 20, 21));
        VERIFY(imported[0].targets.first().label == -1 && imported[0].note.isEmpty());
        VERIFY(imported[1].targets.first().label == 7 && !imported[1].note.isEmpty());
        qInfo() << "PASS Windows 48M split timestamps, spaced TXT, bounds and line separation";
    }
    save->click();
    VERIFY(!save->isChecked());
    auto *guide = page.findChild<QTableWidget *>("tofuGuidance");
    const auto prior = guide->rowCount();
    peer->write(result(503) + result(504));
    VERIFY(until([&] { return guide->rowCount() == prior + 2; }));
    VERIFY(list("503_*.txt").isEmpty() && list("504_*.txt").isEmpty());
    qInfo() << "PASS AI-only TXT, same-stem late JPEG, collision preservation, no stale ID fallback or "
               "post-stop writes";
#ifdef Q_OS_WIN
    auto *format = page.findChild<QAction *>("tofuTvmsTxt");
    VERIFY(format && format->isEnabled() && format->isCheckable() && !format->isChecked());
    auto checkReports = [&](int base, bool tvms) -> int {
        const auto empty = [](int id) {
            return tofu::request(5, {{"ControlType", "AIInfo"}, {"Index", id},
                                     {"ObjectCount", 0}, {"Object", QJsonObject{}}});
        };
        const auto files = [&](int id, const QString &ext) {
            return list(QString::number(id) + "_*." + ext);
        };
        // Detection first (including an exact retransmission), then image first.
        // The following JPEG is a barrier so absence checks cannot pass early.
        peer->write(empty(base) + empty(base) + picture(jpeg, base + 1));
        VERIFY(until([&] { return files(base + 1, "jpg").size() == 1; }));
        VERIFY(files(base, "txt").size() == (tvms ? 0 : 1) && files(base + 1, "txt").isEmpty());
        peer->write(picture(jpeg, base) + picture(jpeg, base) + empty(base + 1) + empty(base + 1) +
                    result(base + 2) + picture(jpeg, base + 2) + picture(jpeg, base + 3) + result(base + 3));
        VERIFY(until([&] { return files(base + 3, "txt").size() == 1; }));
        VERIFY(save->isChecked());
        int seen = 0;
        for (const auto &frame : tofu::openFolder(log.path())) {
            const int id = frame.id.toInt();
            if (id < base || id > base + 3)
                continue;
            ++seen;
            const bool boxed = id >= base + 2;
            const bool paired = boxed || !tvms;
            VERIFY(files(id, "jpg").size() == 1 && read(frame.path) == jpeg);
            VERIFY(files(id, "txt").size() == int(paired) && frame.hasInfo == paired &&
                   frame.targets.size() == int(boxed));
            const auto sidecar = frame.path.chopped(4) + ".txt";
            VERIFY(QFileInfo::exists(sidecar) == paired);
            if (boxed) {
                VERIFY(frame.targets.first().label == (tvms ? -1 : 7));
                VERIFY(frame.targets.first().bounds == QRect(10, 11, 20, 21));
            } else if (paired) {
                VERIFY(QFileInfo(sidecar).size() == 0);
            }
        }
        VERIFY(seen == 4);
        return 0;
    };
    startSaving();
    VERIFY(save->isChecked() && checkReports(510, false) == 0);
    save->click();
    format->trigger();
    startSaving();
    VERIFY(save->isChecked() && format->isChecked() && !format->isEnabled());
    VERIFY(checkReports(520, true) == 0);
    qInfo() << "PASS Windows zero detections in both orders, TVMS JPEG only and default empty TXT";
    const QByteArray coords = "index=0  _left=10  _top=11  _right=30  _bottom=32   \n";
    peer->write(result(505) + picture(jpeg, 506));
    VERIFY(until([&] { return list("505_*.txt").size() == 1 && list("506_*.jpg").size() == 1; }));
    const auto early = archive.filePath(list("505_*.txt").first());
    const auto image = archive.filePath(list("506_*.jpg").first());
    VERIFY(read(early) == coords && read(image) == jpeg);
    peer->write(picture(jpeg, 505) + result(506));
    VERIFY(until([&] { return list("505_*.jpg").size() == 1 && list("506_*.txt").size() == 1; }));
    VERIFY(read(early.chopped(4) + ".jpg") == jpeg && read(image.chopped(4) + ".txt") == coords &&
           read(early) == coords && read(first) == label);
    save->click();
    VERIFY(!save->isChecked() && format->isEnabled() && format->isChecked());
    int reloadedCount = 0;
    for (const auto &frame : tofu::openFolder(log.path())) {
        if (frame.id != "505" && frame.id != "506")
            continue;
        VERIFY(frame.note.isEmpty() && frame.hasInfo && frame.targets.size() == 1 &&
               frame.targets.first().label == -1 && frame.targets.first().bounds == QRect(10, 11, 20, 21));
        ++reloadedCount;
    }
    VERIFY(reloadedCount == 2);
    format->trigger();
    VERIFY(!format->isChecked());
    qInfo() << "PASS Windows TVMS TXT auto-save, both arrival orders and original JPEG bytes";
#endif
    page.setControlPort(19087);
    VERIFY(state->text().contains("AI 19087 · 未绑定"));
    page.setBandSession(host, true);
    page.setBandSession(host, false);
    VERIFY(state->text().contains("未绑定") && state->text().contains("已接收"));
    page.setBandSession(host, true);
    area->click();
    VERIFY(area->isChecked());
    peer->abort();
    VERIFY(until([&] { return entry->isEnabled() && !page.connectedPort(); }));
    VERIFY(state->text().contains("未连接") && state->text().contains("未绑定") && !page.hasPreview());
    VERIFY(!area->isChecked() && !area->isEnabled());
    prefs.remove("tofu/serverIp");
    prefs.remove("tofu/serverJsonPort");
    prefs.remove("tofu/serverAIPort");
    qInfo()
        << "PASS 48M paired entry, invalid/cancel/stale paths, endpoint memory, independent JSON/AI states";
    return 0;
}

// Run last. Language is installed once for the lifetime of this test process.
int checkEnglishFields() {
    QSettings().setValue("desktop/language", 1);
    ui::installLanguage();
    TofuPage page;
    page.resize(1320, 800);
    page.show();
    wait(30);
#ifdef Q_OS_WIN
    auto *format = page.findChild<QAction *>("tofuTvmsTxt");
    VERIFY(format && format->text().contains("TVMS TXT") && format->text().contains("no classes") &&
           format->toolTip().contains("Auto Save") && !format->isChecked());
#endif
    auto capture = [&](const QString &name) {
        const auto folder = qEnvironmentVariable("TOFU6_FENCE_CAPTURE");
        return folder.isEmpty() ||
               (QDir().mkpath(folder) && page.grab().save(QDir(folder).filePath(name + ".png")));
    };
    auto *fields = page.findChild<QTableWidget *>("tofuSettings");
    auto *picker = page.findChild<QComboBox *>("tofuField");
    const QRegularExpression han("[\\x{4e00}-\\x{9fff}]");
    VERIFY(fields && picker && ui::english());
    int offsets = 0;
    for (int row = 0; row < fields->rowCount(); ++row) {
        const auto *cell = fields->item(row, 0);
        if (cell && (cell->text().contains(han) || cell->toolTip().contains(han)))
            qWarning() << row << cell->text() << cell->toolTip();
        VERIFY(cell && !cell->text().contains(han) && !cell->toolTip().contains(han));
        const auto field = cell->data(Qt::UserRole).toString();
        if (!field.contains("ZoomOffset"))
            continue;
        const auto expected = QString("%1 %2 zoom %3 offset (°)")
                                  .arg(field.endsWith("_IR") ? "IR" : "Visible",
                                       field.startsWith("Min") ? "low" : "high", field.mid(13, 1));
        VERIFY(cell->text() == expected && picker->findData(field) >= 0);
        VERIFY(picker->itemText(picker->findData(field)) == expected);
        ++offsets;
    }
    VERIFY(offsets == 8 && capture("paired-fields-en"));
    auto *demo = page.findChild<QAction *>("tofuDemo");
    auto *detail = page.findChild<QLabel *>("tofuFrameDetails");
    auto *totals = page.findChild<QLabel *>("tofuFrameTotals");
    auto *tabs = page.findChild<QTabWidget *>("tofuPages");
    auto *classes = page.findChild<QComboBox *>("tofuClassFilter");
    VERIFY(demo && detail && totals && tabs && classes);
    demo->trigger();
    VERIFY(until([&] { return page.hasPreview() && detail->toolTip().contains("Synthetic demo"); }));
    tabs->setCurrentIndex(2);
    VERIFY(classes->count() == 4 && classes->itemText(0) == "All classes");
    for (int i = 0; i < classes->count(); ++i)
        VERIFY(!classes->itemText(i).contains(han));
    VERIFY(classes->itemText(classes->findData(7)).contains("Class 7") && totals->text().contains("5 frames"));
    VERIFY(!totals->text().contains(han) && !detail->toolTip().contains(han));
    VERIFY(capture("paired-classes-en"));
    qInfo() << "PASS 48M English display, 8 visible and IR offsets, settings keys, class filter and counts";
    return 0;
}
