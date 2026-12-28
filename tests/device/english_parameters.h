#pragma once

// A translated empty catalog does not exercise any labels generated from
// device replies. Use the isolated training peer to populate the real form.
static int englishParameters(Workbench &training, const QString &screens) {
    const QRegularExpression chinese("[\\x{4E00}-\\x{9FFF}]");
    auto *settings = training.findChild<QPushButton *>("practiceSettings");
    auto *list = training.findChild<QListWidget *>("deviceCatalog");
    auto *save = training.findChild<QPushButton *>("deviceSaveGroups");
    auto *write = training.findChild<QPushButton *>("deviceWriteItem");
    EXPECT(settings && list && save && write);
    settings->click();
    auto *page = list->parentWidget();
    QWidget *parent = page;
    while (parent && !qobject_cast<QTabWidget *>(parent))
        parent = parent->parentWidget();
    auto *tabs = qobject_cast<QTabWidget *>(parent);
    EXPECT(tabs);
    tabs->setCurrentWidget(page);
    QApplication::processEvents();
    QPushButton *read = nullptr;
    for (auto *button : page->findChildren<QPushButton *>())
        if (button->text() == ui::text("读取全部"))
            read = button;
    EXPECT(read && read->isEnabled() && read->isVisible());
    read->click();
    auto ready = [&] {
        for (int i = 0; i < list->count(); ++i)
            if (!list->item(i)->text().endsWith("✓"))
                return false;
        return true;
    };
    QElapsedTimer clock;
    clock.start();
    while (!ready() && clock.elapsed() < 5000) {
        QEventLoop loop;
        QTimer::singleShot(20, &loop, &QEventLoop::quit);
        loop.exec();
    }
    EXPECT(ready() && list->count() == 23);
    QStringList missed;
    auto check = [&](const QString &s) {
        if (s.contains(chinese))
            missed << s.left(50);
    };
    int confirmation = 0;
    for (int i = 0; i < list->count(); ++i) {
        list->setCurrentRow(i);
        QApplication::processEvents();
        check(list->item(i)->text());
        for (auto *label : page->findChildren<QLabel *>())
            if (label->isVisible())
                check(label->text());
        for (auto *box : page->findChildren<QComboBox *>())
            if (box->isVisible())
                for (int j = 0; j < box->count(); ++j)
                    check(box->itemText(j));
        if (list->item(i)->data(Qt::UserRole).toInt() != 0x0E0E)
            continue;
        EXPECT(page->grab().save(screens + "/device-video-read.png"));
        auto *codec = page->findChild<QComboBox *>("deviceCodec");
        EXPECT(codec && codec->isEnabled() && write->isEnabled());
#ifdef Q_OS_WIN
        auto *resolution = page->findChild<QComboBox *>("deviceResolution");
        auto *rate = page->findChild<QComboBox *>("deviceBitRate");
        EXPECT(resolution && rate && resolution->y() < codec->y() && codec->y() < rate->y());
        EXPECT(resolution->currentText() == "1080P" && codec->currentText() == "H264" &&
               rate->currentText() == "2M (2048)" && rate->currentData().toInt() == 2048);
        rate->setCurrentIndex(0);
        const QString proposed = "Device reading 2048 → Proposed 4M (4096)";
        bool preview = false;
        for (auto *label : page->findChildren<QLabel *>())
            if (label->isVisible() && label->text().contains(proposed))
                preview = true;
        EXPECT(preview && rate->currentData().toInt() == 4096);
#endif
        codec->setCurrentIndex(codec->currentIndex() ? 0 : 1);
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &training, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                qFatal("Expected device write confirmation");
            check(box->windowTitle());
            check(box->text());
#ifdef Q_OS_WIN
            if (!box->text().contains(proposed) || box->defaultButton() != box->button(QMessageBox::Cancel))
                qFatal("Incorrect encoding change preview or default action");
#endif
            if (box->text().contains("13") && box->text().contains("H.26"))
                ++confirmation;
            box->button(QMessageBox::Cancel)->click();
        });
        timer.start(25);
        write->click();
    }
    EXPECT(confirmation == 1);
    int groups = 0;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &training, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        auto *tree = dialog ? dialog->findChild<QTreeWidget *>("deviceParameterDiff") : nullptr;
        if (!tree)
            qFatal("Expected device group picker");
        groups = tree->topLevelItemCount();
        tree->expandAll();
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            for (int col = 0; col < tree->columnCount(); ++col)
                check((*it)->text(col));
        if (!dialog->grab().save(screens + "/device-group-picker.png"))
            qFatal("Could not save group picker screenshot");
        dialog->reject();
    });
    timer.start(25);
    save->click();
    EXPECT(groups == 12);
    missed.removeDuplicates();
    if (!missed.isEmpty())
        qWarning() << "Untranslated parameter text" << missed;
    EXPECT(missed.isEmpty());
    qInfo() << "PASS English 23 live readings, 12 saved groups, video change warning and cancellation";
    return 0;
}
