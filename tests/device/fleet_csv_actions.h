#pragma once
#include "desk/FleetCsv.h"
#include "desk/Workbench.h"
#include <QtWidgets>

inline bool checkFleetCsv(Workbench &window, Store &store, const QDir &out) {
#define CSV_CHECK(test)                                                                                      \
    do {                                                                                                     \
        if (!(test)) {                                                                                       \
            qWarning() << "CSV failed" << __LINE__ << #test;                                                 \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
    // Optional, credential-free fixtures produced by the three original export dialogs.
    const QString reference = qEnvironmentVariable("TOFU6_CSV_REFERENCE");
    if (!reference.isEmpty()) {
        for (const auto &kind : QStringList{"IPC", "GSS", "NVR"}) {
            QFile file(QDir(reference).filePath("orig-" + kind.toLower() + ".csv"));
            CSV_CHECK(file.open(QIODevice::ReadOnly) && file.size() <= 8 * 1024 * 1024);
            const auto input = file.readAll();
            QJsonArray batch;
            CSV_CHECK(FleetCsv::decode(input, kind, batch).isEmpty() && batch.size() == 1);
            Profile profile = Profile::fromJson(batch.first().toObject());
            CSV_CHECK(profile.id == 0 && profile.kind == kind && profile.name == "Sim-" + kind);
            profile.id = 127; // Restore only the synthetic ID to isolate the file format check.
            QByteArray encoded;
            CSV_CHECK(FleetCsv::encode({profile}, kind, encoded).isEmpty() && input == encoded);
            qInfo().noquote() << "PASS original CSV" << kind << input.size()
                              << "bytes including restored test ID";
        }
    }
    QTemporaryDir temp;
    auto *type = window.findChild<QComboBox *>("fleetFilter");
    auto *keyword = window.findChild<QLineEdit *>("fleetSearch");
    CSV_CHECK(temp.isValid() && type && keyword);
    const auto initial = store.profiles();
    const auto rights = store.permissions;
    auto rows = [&] {
        QList<Profile> items;
        for (const auto &p : store.profiles())
            if (p.name.startsWith("CSV-"))
                items << p;
        return items;
    };
    enum Action {
        CancelPicker,
        Cancel,
        Accept,
        Warning,
        ScopeChanged,
        NoAccess,
        RowsChanged,
        ReplaceCancel,
        ReplaceNoAccess,
        Replace
    };
    auto useCsv = [&](bool importing, const QString &path, Action action) {
        const auto kind = type->currentData().toString();
        auto *button = window.findChild<QPushButton *>(importing ? "fleetImport" : "fleetExport");
        if (!button || !button->isVisible() || !button->isEnabled())
            return false;
        bool pickerOk = false, result = false;
        const auto term = keyword->text();
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto *picker = qobject_cast<QFileDialog *>(dialog)) {
                const auto formats = picker->nameFilters();
                const auto csv = formats.filter("*.csv");
                pickerOk =
                    formats.value(0) == "JSON (*.json)" &&
                    (kind.isEmpty() ? formats.size() == 1 : csv.size() == 1 && csv.first().contains(kind));
                auto *notice = picker->findChild<QLabel *>("fleetCsvNotice");
                if (!kind.isEmpty())
                    pickerOk = pickerOk && notice && notice->isVisible() &&
                               notice->text().contains(FleetCsv::describe(kind));
                if (action == CancelPicker || !pickerOk || csv.isEmpty()) {
                    result = action == CancelPicker && pickerOk;
                    picker->reject();
                    return;
                }
                QComboBox *format = nullptr;
                for (auto *combo : picker->findChildren<QComboBox *>())
                    if (combo->findText(csv.first()) >= 0)
                        format = combo;
                if (!format)
                    return picker->reject();
                format->setCurrentIndex(format->findText(csv.first()));
                QMetaObject::invokeMethod(format, "activated", Qt::DirectConnection,
                                          Q_ARG(int, format->currentIndex()));
                if (action == Cancel && !importing) {
                    // Keep the selected format and warnings. Omit paths and the user's home folder.
                    QRect area = picker->rect();
                    area.setTop(format->mapTo(picker, QPoint(0, 0)).y());
                    pickerOk =
                        pickerOk && picker->grab(area).save(out.filePath("csv-picker-" + kind + ".png"));
                }
                picker->setDirectory(QFileInfo(path).absolutePath());
                const auto typed = !importing && action == Accept ? path.chopped(4) : path;
                picker->selectFile(typed);
                if (auto *field = picker->findChild<QLineEdit *>("fileNameEdit"))
                    field->setText(QFileInfo(typed).fileName());
                if (picker->selectedNameFilter() != csv.first() || picker->selectedFiles().value(0) != path) {
                    qWarning() << "Unexpected CSV filter or suffix" << picker->selectedNameFilter()
                               << picker->defaultSuffix()
                               << QFileInfo(picker->selectedFiles().value(0)).suffix();
                    return picker->reject();
                }
                QMetaObject::invokeMethod(picker, "accept", Qt::DirectConnection);
                return;
            }
            auto *box = qobject_cast<QMessageBox *>(dialog);
            if (!box || !pickerOk || box->text().contains("blocked-marker")) {
                dialog->reject();
                return;
            }
            if (action == Warning) {
                result = box->icon() == QMessageBox::Warning;
                box->reject();
                return;
            }
            const bool replacing = action == ReplaceCancel || action == ReplaceNoAccess || action == Replace;
            if (replacing && box->objectName() == "fleetCsvReplaceConfirm") {
                result = box->defaultButton() == box->button(QMessageBox::Cancel) &&
                         box->text().contains(kind) && box->text().contains("共 3 条") &&
                         box->text().contains("未显示的 1 条") && box->text().contains("导入 2 条") &&
                         box->informativeText().contains("无法撤销") &&
                         box->grab().save(out.filePath("csv-replace-" + kind + ".png"));
                if (action == ReplaceNoAccess)
                    store.permissions = 1;
                box->button(!result || action == ReplaceCancel ? QMessageBox::Cancel : QMessageBox::Yes)
                    ->click();
                return;
            }
            const QString expected = importing ? "fleetCsvImportConfirm" : "fleetCsvExportConfirm";
            if (box->objectName() != expected || box->defaultButton() != box->button(QMessageBox::Cancel) ||
                !box->button(QMessageBox::Yes) || !box->text().contains(kind) ||
                !box->text().contains("2 条") || !box->text().contains("用户名") ||
                !box->text().contains("密码") || !box->text().contains(FleetCsv::describe(kind))) {
                dialog->reject();
                return;
            }
            if (action == Cancel &&
                !box->grab().save(
                    out.filePath(QString("csv-%1-%2.png").arg(importing ? "import" : "export", kind)))) {
                dialog->reject();
                return;
            }
            if (replacing) {
                auto *button = box->findChild<QPushButton *>("fleetCsvReplace");
                if (!button || !button->isVisible() || !button->isEnabled())
                    return dialog->reject();
                if (action == ReplaceCancel && !box->grab().save(out.filePath("csv-choice-" + kind + ".png")))
                    return dialog->reject();
                button->click();
                return;
            }
            if (action == ScopeChanged)
                keyword->clear();
            if (action == NoAccess)
                store.permissions = 1;
            if (action == RowsChanged) {
                auto items = rows();
                if (items.isEmpty())
                    return dialog->reject();
                items.first().note = "changed";
                if (!store.save(items.first()))
                    return dialog->reject();
            }
            result = true;
            box->button(action == Cancel ? QMessageBox::Cancel : QMessageBox::Yes)->click();
        });
        timer.start(30);
        button->click();
        timer.stop();
        store.permissions = rights;
        keyword->setText(term);
        return pickerOk && result;
    };
    type->setCurrentIndex(0);
    CSV_CHECK(useCsv(true, {}, CancelPicker) && useCsv(false, {}, CancelPicker));
    for (const QString &page : QStringList{"录像机管理", "广域光电搜索器", "摄像机管理"}) {
        auto *nav = window.findChild<QAbstractButton *>("goto" + page);
        CSV_CHECK(nav && nav->isVisible() && nav->isEnabled());
        nav->click();
        qApp->processEvents();
        const QString kind = type->currentData().toString();
        const int fields = kind == "IPC" ? 27 : kind == "NVR" ? 8 : 20;
        const int account = kind == "IPC" ? 17 : kind == "NVR" ? 4 : 11;
        const auto file = temp.filePath(kind + ".csv");
        keyword->setText("CSV-");
        for (const QString &name : QStringList{"Z", "A"}) {
            Profile p;
            p.name = "CSV-" + kind + "-" + name;
            p.kind = kind;
            p.ip = name == "Z" ? "127.0.0.75" : "127.0.0.76";
            if (kind == "IPC")
                p.onvifEndpoint = "http://" + p.ip + "/onvif/device_service";
            CSV_CHECK(store.save(p));
        }
        CSV_CHECK(rows().size() == 2 && store.profiles().size() == initial.size() + 2);
        for (auto action : {CancelPicker, Cancel, ScopeChanged, NoAccess, RowsChanged})
            CSV_CHECK(useCsv(false, file, action) && !QFileInfo::exists(file));
        const auto wrongExtension = temp.filePath(kind + ".json");
        CSV_CHECK(useCsv(false, wrongExtension, Warning) && !QFileInfo::exists(wrongExtension));
        CSV_CHECK(useCsv(false, file, Accept));
        QFile result(file);
        CSV_CHECK(result.open(QIODevice::ReadOnly));
        const QByteArray bytes = result.readAll();
        result.close();
        const auto lines = QString::fromUtf8(bytes).replace("\r\n", "\n").split('\n', Qt::SkipEmptyParts);
        CSV_CHECK(lines.size() == 3 && lines.first().split(',') == FleetCsv::columns(kind));
        const auto first = lines.at(1).split(','), second = lines.at(2).split(',');
        CSV_CHECK(first.size() == fields && second.size() == fields &&
                  first.at(0).toInt() < second.at(0).toInt() && first.at(1) == "CSV-" + kind + "-Z" &&
                  second.at(1) == "CSV-" + kind + "-A");
        for (int index : {account, account + 1})
            CSV_CHECK(first.at(index).isEmpty() && second.at(index).isEmpty());
        CSV_CHECK(store.removeBatch(rows()));
        for (auto action : {CancelPicker, Cancel, ScopeChanged, NoAccess})
            CSV_CHECK(useCsv(true, file, action) && store.profiles().size() == initial.size());
        auto rejected = [&](const QByteArray &invalid) {
            QFile bad(temp.filePath("invalid.csv"));
            if (!bad.open(QIODevice::WriteOnly) || bad.write(invalid) != invalid.size())
                return false;
            bad.close();
            return useCsv(true, bad.fileName(), Warning) && store.profiles().size() == initial.size();
        };
        auto wrong = lines;
        wrong.first() = FleetCsv::columns(kind == "IPC" ? "NVR" : "IPC").join(',');
        CSV_CHECK(rejected(wrong.join('\n').toUtf8()));
        for (int index : {account, account + 1}) {
            auto altered = second;
            altered[index] = "blocked-marker";
            wrong = lines;
            wrong.last() = altered.join(',');
            CSV_CHECK(rejected(wrong.join('\n').toUtf8()));
        }
        if (kind == "IPC") {
            CSV_CHECK(rejected(QByteArray(8 * 1024 * 1024 + 1, 'x')));
            CSV_CHECK(rejected(lines.first().toUtf8() + "\n" + (lines[1].toUtf8() + "\n").repeated(2001)));
            CSV_CHECK(rejected(bytes + QByteArray(1, char(0xff))));
        }
        CSV_CHECK(useCsv(true, file, Accept));
        const auto imported = rows();
        CSV_CHECK(imported.size() == 2 && store.profiles().size() == initial.size() + 2);
        for (const auto &p : imported)
            CSV_CHECK(p.kind == kind && p.name.startsWith("CSV-" + kind + "-") &&
                      p.ip == (p.name.endsWith("Z") ? "127.0.0.75" : "127.0.0.76"));
        CSV_CHECK(keyword->text() == "CSV-" && type->currentData() == kind);
        Profile hidden;
        hidden.kind = kind;
        hidden.name = "Filtered " + kind;
        hidden.ip = "127.0.0.77";
        CSV_CHECK(store.save(hidden));
        const auto before = store.profiles();
        CSV_CHECK(initial.isEmpty() && before.size() == 3);
        for (auto action : {ReplaceCancel, ReplaceNoAccess}) {
            CSV_CHECK(useCsv(true, file, action));
            const auto after = store.profiles();
            CSV_CHECK(after.size() == before.size());
            for (int i = 0; i < after.size(); ++i)
                CSV_CHECK(after[i].id == before[i].id && after[i].toJson() == before[i].toJson());
        }
        CSV_CHECK(useCsv(true, file, Replace));
        const auto replaced = rows();
        CSV_CHECK(replaced.size() == 2 && store.profiles().size() == 2);
        for (int i = 0; i < replaced.size(); ++i) {
            CSV_CHECK(replaced[i].toJson() == imported[i].toJson());
            for (const auto &old : before)
                CSV_CHECK(replaced[i].id != old.id);
        }
        CSV_CHECK(keyword->text() == "CSV-" && type->currentData() == kind);
        CSV_CHECK(store.removeBatch(replaced));
        qInfo().noquote() << "PASS whole-kind CSV replacement" << kind;
        keyword->clear();
        qInfo()
            << "PASS original CSV filter, ordered export, confirmation, scoped import, credentials, stale "
               "dialogs and permissions"
            << kind;
    }
    const auto remaining = store.profiles();
    CSV_CHECK(remaining.size() == initial.size());
    for (int i = 0; i < remaining.size(); ++i)
        CSV_CHECK(remaining.at(i).id == initial.at(i).id &&
                  remaining.at(i).toJson() == initial.at(i).toJson());
    return true;
#undef CSV_CHECK
}
