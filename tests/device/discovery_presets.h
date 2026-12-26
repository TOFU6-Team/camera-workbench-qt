// Drive the actual popup view. setCurrentIndex alone would not exercise the
// user's activated signal or distinguish a restored edit from a selected row.
bool selectPreset(QComboBox *box, int row) {
    if (!box || !box->isEnabled() || !box->isVisible() || row < 0 || row >= box->count())
        return false;
    const auto index = box->model()->index(row, 0);
    bool chosen = false;
    QObject guard;
    QObject::connect(box, &QComboBox::activated, &guard, [&](int selected) { chosen = selected == row; });
    box->showPopup();
    spin(10);
    auto *view = box->view();
    if (!view->isVisible())
        return false;
    view->setCurrentIndex(index);
    QKeyEvent confirm(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(view, &confirm);
    spin(10);
    return chosen && !view->isVisible() && box->currentIndex() == row &&
           box->currentText() == box->itemText(row);
}

bool searchPresets(Simulator &s, const QString &out) {
    QSettings prefs;
    prefs.remove("discovery");
    const auto next = [&] {
        auto *pane = discovery::embedded([](const QList<QUrl> &) { return false; }, s.server.localPort());
        pane->setProperty("deviceKind", "IPC");
        pane->resize(1380, 270);
        pane->show();
        spin(25);
        return pane;
    };
    QScopedPointer<QWidget> panel(next());
    auto combo = [&](QString key) { return panel->findChild<QComboBox *>("search" + key); };
    auto btn = [&](QString key) { return panel->findChild<QPushButton *>("search" + key); };
    auto *advanced = panel->findChild<QCheckBox *>("searchAdvanced");
    auto *rows = panel->findChild<QTableWidget *>("searchResults");
    auto *address = combo("DeviceHistory"), *filter = combo("Filter"), *interval = combo("Interval"),
         *clear = combo("Clear");
    ASSERT_OK(s.server.localAddress() == QHostAddress::LocalHost && s.server.localPort() && advanced &&
              rows && address && filter && interval && clear && btn("One") && !advanced->isChecked());
    const QList<QWidget *> hidden{address, filter, interval, clear, btn("One")};
    for (auto *control : hidden)
        ASSERT_OK(!control->isVisible());
    advanced->click();
    for (auto *control : hidden)
        ASSERT_OK(control->isVisible() && control->isEnabled());
    const QStringList filters{"none", ":80", ":8000", ":2000", ".1."};
    const QStringList delays{"100", "500", "1000", "2000", "3000"};
    ASSERT_OK(!address->count() && address->currentText().isEmpty() && address->isEditable());
    ASSERT_OK(filter->count() == filters.size() && filter->currentIndex() == 0 && filter->isEditable());
    ASSERT_OK(interval->count() == delays.size() && interval->currentIndex() == 1 &&
              interval->currentText() == "500" && interval->isEditable());
    ASSERT_OK(clear->count() == 2 && !clear->isEditable() && clear->currentIndex() == 0 &&
              clear->itemText(0) == "搜索前清空" && clear->itemData(0).toBool() &&
              clear->itemText(1) == "保留已有结果" && !clear->itemData(1).toBool());
    for (int i = 0; i < 5; ++i)
        ASSERT_OK(filter->itemText(i) == filters.at(i) && interval->itemText(i) == delays.at(i));
    const auto before = s.ids.size();
    ASSERT_OK(selectPreset(clear, 1));
    address->setEditText("bad");
    btn("One")->click();
    ASSERT_OK(s.ids.size() == before && clear->currentIndex() == 1 && !btn("Stop")->isEnabled());
    address->setEditText("https://127.0.0.1:9001/sample");
    ASSERT_OK(btn("One")->text() == "手工录入");
    btn("One")->click();
    ASSERT_OK(rows->rowCount() == 1 && clear->currentIndex() == 0 && address->count() == 1 &&
              address->itemText(0) == "127.0.0.1" && selectPreset(address, 0));
    ASSERT_OK(btn("One")->text() == "单播搜索" && s.ids.size() == before);
    ASSERT_OK(panel->grab().save(out + "/search-presets.png"));
    s.silent = true;
    ASSERT_OK(selectPreset(clear, 1));
    btn("All")->click();
    ASSERT_OK(btn("Stop")->isEnabled() && rows->rowCount() == 1);
    btn("Stop")->click();
    ASSERT_OK(waitUntil([&] { return s.ids.size() > before; }));
    ASSERT_OK(s.ids.size() == before + 1 && rows->rowCount() == 1);
    btn("One")->click();
    ASSERT_OK(waitUntil([&] { return s.ids.size() == before + 2; }) && !rows->rowCount() &&
              clear->currentIndex() == 0 && !prefs.value("discovery/clear", true).toBool());
    btn("Stop")->click();
    s.silent = false;
    auto single = [&](const QString &endpoint, bool match, bool expire = false) {
        s.service = endpoint;
        const auto count = s.ids.size();
        QElapsedTimer elapsed;
        elapsed.start();
        btn("One")->click();
        ASSERT_OK(!btn("All")->isEnabled() && btn("Stop")->isEnabled());
        for (auto *control : hidden)
            ASSERT_OK(!control->isEnabled());
        ASSERT_OK(waitUntil([&] { return s.ids.size() == count + 1; }));
        if (match)
            ASSERT_OK(waitUntil([&] { return rows->rowCount() == 1; }) &&
                      rows->item(0, 2)->text() == QUrl(endpoint).toString(QUrl::FullyEncoded));
        else {
            spin(100);
            ASSERT_OK(!rows->rowCount());
        }
        if (expire)
            ASSERT_OK(waitUntil([&] { return btn("One")->isEnabled(); }) && elapsed.elapsed() >= 850);
        else
            btn("Stop")->click();
        ASSERT_OK(s.ids.size() == count + 1 && s.variants.last() == "Device" &&
                  s.probeBodies.last() == "scope" && btn("All")->isEnabled() && !btn("Stop")->isEnabled());
        return true;
    };
    const QString base = "http://127.0.0.1";
    ASSERT_OK(selectPreset(filter, 0) && single(base + ":8000/camera", true, true));
    ASSERT_OK(selectPreset(filter, 1) && single(base + ":80/camera", false) &&
              single(base + ":8000/camera", false) && single(base + "/name:sub", false) &&
              single(base + "/name%3Asub", true) && single("https://127.0.0.1/path", true));
    ASSERT_OK(selectPreset(filter, 2) && single(base + ":8000/camera", true) &&
              single(base + ":2000/camera", false));
    ASSERT_OK(selectPreset(filter, 3) && single(base + ":2000/camera", true) &&
              single(base + ":8000/camera", false));
    ASSERT_OK(selectPreset(filter, 4) && single(base + "/v.1.0/camera", true) &&
              single(base + "/v.2.0/camera", false));
    filter->setEditText("Camera");
    ASSERT_OK(single(base + "/camera", false) && single(base + "/Camera", true) && filter->count() == 5);
    ASSERT_OK(panel->grab().save(out + "/search-single.png"));
    s.service.clear();
    ASSERT_OK(selectPreset(filter, 2));
    for (int i = 0; i < delays.size(); ++i) {
        ASSERT_OK(selectPreset(interval, i));
        const int ms = delays.at(i).toInt();
        const auto count = s.ids.size();
        QElapsedTimer elapsed;
        elapsed.start();
        btn("All")->click();
        ASSERT_OK(!rows->rowCount() && !interval->isEnabled());
        ASSERT_OK(waitUntil([&] { return s.ids.size() >= count + 2; }, ms + 2000));
        ASSERT_OK(elapsed.elapsed() >= ms * 8 / 10 && s.variants.at(count) == "NetworkVideoTransmitter" &&
                  s.variants.at(count + 1) == "Device" && rows->rowCount() == 1);
        if (i <= 1) {
            const int expected = qMax(2000, 4 * ms + 500);
            ASSERT_OK(waitUntil([&] { return btn("All")->isEnabled(); }, expected + 1500));
            ASSERT_OK(s.ids.size() == count + 4 && elapsed.elapsed() >= expected * 8 / 10);
        } else
            btn("Stop")->click();
        qInfo() << "PASS original search timer branch, selected ms" << ms << "datagrams"
                << s.ids.size() - count << "elapsed" << elapsed.elapsed();
    }
    ASSERT_OK(selectPreset(filter, 3) && selectPreset(clear, 1));
    const auto total = s.ids.size();
    panel.reset(next());
    ASSERT_OK(combo("DeviceHistory")->isVisible() && combo("Filter")->currentIndex() == 3 &&
              combo("Filter")->currentText() == ":2000" && combo("Interval")->currentIndex() == 4 &&
              combo("Interval")->currentText() == "3000" && combo("Clear")->currentIndex() == 1);
    ASSERT_OK(panel->grab().save(out + "/search-restored.png"));
    panel->findChild<QCheckBox *>("searchAdvanced")->click();
    panel.reset(next());
    ASSERT_OK(!combo("Filter")->isVisible() && combo("Filter")->currentText() == ":2000" &&
              !btn("One")->isVisible() && total == s.ids.size());
    btn("All")->click();
    ASSERT_OK(waitUntil([&] { return s.ids.size() == total + 1; }));
    spin(120);
    ASSERT_OK(!panel->findChild<QTableWidget *>("searchResults")->rowCount());
    btn("Stop")->click();
    panel.reset();
    prefs.setValue("discovery/filter", "Arbitrary");
    prefs.setValue("discovery/interval", 655);
    panel.reset(next());
    ASSERT_OK(combo("Filter")->currentIndex() == -1 && combo("Filter")->currentText() == "Arbitrary" &&
              combo("Interval")->currentIndex() == -1 && combo("Interval")->currentText() == "655");
    panel.reset();
    prefs.remove("discovery");
    qInfo()
        << "PASS hidden search one, five filters, reset and keep, history, five intervals, reopen and fold";
    return true;
}
