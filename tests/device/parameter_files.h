// Part of the persistent-session fixture. Each unexpected request fails the peer's step check.
bool parameterFiles(QWidget *tab, QListWidget *catalog, const std::function<int()> &value) {
    namespace pf = ParameterFile;
    const auto one = QByteArray::fromHex("0001");
    const auto example = QByteArray::fromHex("00aabbcc00ddee000000110000000000000000");
    if (pf::applicable(0x0B23, one, {2}) || pf::applicable(0x0B23, one, {0, 1}) ||
        pf::applicable(0x0B10, QByteArray(15, 0), {1}) ||
        pf::applicable(0x0E0E, example, {0, 42, 0}) || !pf::applicable(0x0E0E, example, {0, 4096, 0}) ||
        pf::applicable(0x0B0D, QByteArray(13, 0), {1, 1, 4, 2, 0, 0}) ||
        pf::applicable(0x0B0D, QByteArray(13, 0), {1, 1, 0, 3, 0, 0}) ||
        pf::applicable(0x0B34, QByteArray(17, 0), QList<int>(10, 0)) ||
        pf::applicable(0x0B11, QByteArray(15, 0), {-1, 2, 3, 4, 5}) ||
        !pf::snapshot({{0x0B13, "private"}, {0x0B09, one}, {0x0B10, "private"}}).isEmpty())
        return false;
    QTemporaryDir temp;
    const auto path = temp.filePath("分组 settings.json");
    auto *save = tab->findChild<QPushButton *>("deviceSaveGroups");
    auto *load = tab->findChild<QPushButton *>("deviceLoadGroups");
    auto *clear = tab->findChild<QPushButton *>("deviceDiscardGroups");
    if (!temp.isValid() || !save || !save->isEnabled() || !load || !load->isEnabled() || !clear)
        return false;
    auto choose = [&](bool saving, bool cancel, bool single) {
        QTimer timer;
        int files = 0, dialogs = 0;
        QObject::connect(&timer, &QTimer::timeout, tab, [&] {
            auto *dialog = QApplication::activeModalWidget();
            if (!dialog)
                return;
            if (auto *file = qobject_cast<QFileDialog *>(dialog)) {
                if (++files > 1)
                    qFatal("Could not select parameter file");
                file->findChild<QLineEdit *>("fileNameEdit")->setText(path);
                QMetaObject::invokeMethod(file, "accept");
                return;
            }
            if (dialog->objectName() != "deviceParameterSelection" || ++dialogs > 1)
                qFatal("Unexpected parameter dialog");
            auto *tree = dialog->findChild<QTreeWidget *>("deviceParameterDiff");
            auto *all = dialog->findChild<QCheckBox *>("deviceParameterSelectAll");
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            auto *ok = buttons->button(QDialogButtonBox::Ok);
            if (!all || !tree || !all->isEnabled() || ok->isEnabled() != saving)
                qFatal("Bad default selection");
            all->click();
            if (ok->isEnabled() == saving)
                qFatal("Select all did not change selection");
            int found = 0;
            for (int i = 0; i < tree->topLevelItemCount(); ++i) {
                auto *row = tree->topLevelItem(i);
                const int code = row->data(0, Qt::UserRole).toInt();
                if (code != 0x0B23 && code != 0x0B42)
                    continue;
                if (row->childCount() != 1 || row->isDisabled())
                    qFatal("Missing file fields");
                if (!saving && code == 0x0B23 &&
                    (!row->child(0)->text(1).contains("(1)") || !row->child(0)->text(2).contains("(0)")))
                    qFatal("Reversed file comparison");
                row->setCheckState(0, single && code == 0x0B42 ? Qt::Unchecked : Qt::Checked);
                ++found;
            }
            if (found != 2 || !ok->isEnabled())
                qFatal("Missing saved groups");
            buttons->button(cancel ? QDialogButtonBox::Cancel : QDialogButtonBox::Ok)->click();
        });
        timer.start(25);
        (saving ? save : load)->click();
        timer.stop();
        QApplication::processEvents();
        return files == 1 && dialogs == 1;
    };
    if (!choose(true, false, false))
        return false;
    auto groups = pf::load(path);
    if (groups.size() != 2 || groups.value(0x0B23) != QList<int>{1} || groups.value(0x0B42) != QList<int>{0})
        return false;
    const auto invalid = temp.filePath("invalid.json");
    for (QByteArray raw : QList<QByteArray>{"{}", QByteArray(65537, ' '), "0.5", "true", "2147483648",
                                            "null", "\"0\"", "[]", "0"}) {
        QFile bad(invalid);
        if (!bad.open(QIODevice::WriteOnly | QIODevice::Truncate))
            return false;
        const auto version = raw == "0" ? "2" : "1";
        bad.write(QByteArray("{\"format\":\"TOFU6.DeviceParameters\",\"schemaVersion\":") + version +
                  ",\"groups\":{\"lostFollow\":[" + raw + "]}}");
        bad.close();
        if (!pf::load(invalid).isEmpty())
            return false;
    }
    groups[0x0B23] = {0};
    groups[0x0B42] = {1};
    if (!pf::save(path, groups) || !choose(false, true, false) || clear->isVisible() || value() != 1 ||
        !choose(false, false, false) || !clear->isVisible() || value() != 0)
        return false;
    const int first = catalog->currentRow();
    for (int i = 0; i < catalog->count(); ++i)
        if (catalog->item(i)->data(Qt::UserRole).toInt() == 0x0B42)
            catalog->setCurrentRow(i);
    QApplication::processEvents();
    if (value() != 1)
        return false;
    clear->click();
    QApplication::processEvents();
    if (clear->isVisible() || value() != 0)
        return false;
    if (!choose(false, false, true) || catalog->currentRow() != first || value() != 0)
        return false;
    qInfo() << "Parameter files: save subset, validation, compare, cancel, stage, navigate, discard, reload";
    return true;
}
