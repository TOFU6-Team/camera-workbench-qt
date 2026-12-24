#pragma once
#include "desk/JournalOutput.h"
#include <QPrintPreviewDialog>
#include <QPrintPreviewWidget>
#include <QXmlStreamReader>

// Exercise both report layouts through the real log page and native Qt dialogs.
// The fixture spans a year boundary, three display pages and a partly filled last page.
static bool checkLocalReports(const QString &root, QDir out, const QList<QUrl> &opened) {
#define LOG_CHECK(test)                                                                                      \
    do {                                                                                                     \
        if (!(test)) {                                                                                       \
            qCritical() << "Journal output check" << __LINE__ << #test;                                      \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
    Store store(QDir(root).filePath("report.sqlite"));
    QSqlQuery add(store.db);
    LOG_CHECK(store.error.isEmpty() && add.prepare("INSERT INTO diary(stamp,module,source,note,channel,"
                                                   "operator_name) VALUES(?,?,?,?,?,?)"));
    for (int i = 0; i < 65; ++i) {
        const auto t = i == 0    ? "2025-12-30 23:59:59.999"
                       : i == 64 ? "2026-01-02 00:00:00.000"
                       : i == 63 ? "2026-01-01 23:59:59.999"
                                 : "2025-12-31 00:00:00.000";
        const auto text = i == 2 ? QString("=SUM(1,2) <&> \"%1\"\n换行") + QChar(1)
                                 : QString("验收记录 %1").arg(i, 2, 10, QChar('0'));
        add.bindValue(0, t);
        add.bindValue(1, "设备控制");
        add.bindValue(2, "127.0.0.1");
        add.bindValue(3, text);
        add.bindValue(4, i == 1 ? 0 : 2);
        add.bindValue(5, "值班甲");
        LOG_CHECK(add.exec());
    }
    Journal page(store, true);
    page.resize(1120, 680);
    page.show();
    QApplication::processEvents();
    auto *start = page.findChild<QDateEdit *>("periodFrom"),
         *end = page.findChild<QDateEdit *>("periodUntil");
    auto *table = page.findChild<QTableWidget *>("journalTable");
    auto *mode = page.findChild<QComboBox *>("journalOutputMode");
    auto click = [&](QString key) {
        auto *b = page.findChild<QAbstractButton *>(key);
        if (!b || !b->isVisible() || !b->isEnabled())
            return false;
        b->click();
        QApplication::processEvents();
        return true;
    };
    LOG_CHECK(start && end && table && mode && mode->currentIndex() == 0);
    LOG_CHECK(start->date() == QDate::currentDate() && end->date() == start->date().addDays(1));
    auto *from = page.findChild<QCheckBox *>("useFrom");
    auto *until = page.findChild<QCheckBox *>("useUntil");
    LOG_CHECK(from && until && !from->isChecked() && !until->isChecked() && start->isEnabled() &&
              end->isEnabled());
    LOG_CHECK(!mode->isVisible() && page.grab().save(out.filePath("journal-default.png")));
    start->setDate(QDate(2035, 1, 2));
    end->setDate(QDate(2035, 1, 1));
    LOG_CHECK(click("journalQuery") && table->rowCount() == 28 && !from->isChecked());
    LOG_CHECK(click("useUntil") && from->isChecked() && until->isChecked());
    LOG_CHECK(click("useFrom") && !from->isChecked() && !until->isChecked());
    LOG_CHECK(click("useFrom") && from->isChecked() && until->isChecked());
    start->setDate(QDate(2025, 12, 31));
    end->setDate(QDate(2026, 1, 1));
    LOG_CHECK(click("journalQuery") && table->rowCount() == 28 && table->item(0, 1)->text() == "64");
    QStringList visible;
    for (int column = 0; column < table->columnCount(); ++column) {
        int logical = table->horizontalHeader()->logicalIndex(column);
        if (!table->isColumnHidden(logical))
            visible << table->horizontalHeaderItem(logical)->text();
    }
    const QStringList expected{"序号", "时间", "用户", "类型", "内容", "备注"};
    LOG_CHECK(visible == expected && table->item(0, 2)->text().isEmpty() &&
              table->item(0, 0)->text() == "2026-01-01 23:59:59");
    LOG_CHECK(page.grab().save(out.filePath("journal-filtered.png")));
    LOG_CHECK(click("journalLast") && table->rowCount() == 7 && table->item(6, 1)->text() == "2");
    store.operatorName = "值班乙";
    auto audit = [&](const QString &note) {
        QSqlQuery q(store.db);
        q.prepare("SELECT COUNT(*) FROM diary WHERE module='用户操作' AND operator_name='值班乙' "
                  "AND channel=0 AND note=?");
        q.addBindValue(note);
        return q.exec() && q.next() ? q.value(0).toInt() : -1;
    };
    enum Action {
        Open,
        Cancel,
        Close,
        Removed,
        Replaced,
        DenyAfter,
        DenyBefore,
        WrongUser,
        WrongType,
        LogFailure,
        WriteFailure
    };
    auto exportFile = [&](QString key, QString filename, Action action) {
        const auto path = QDir(root).filePath(filename);
        auto issued = [&] { return audit("导出本地日志"); };
        const auto prior = issued();
        const auto launches = opened.size();
        bool selected = false, asked = false, warned = false;
        const bool wrote = action != DenyBefore && action != WrongType && action != WriteFailure;
        const bool logged = wrote && action != LogFailure;
        const bool changed = action == WrongUser || action == DenyAfter || action == DenyBefore;
        const bool warning = changed || action == Removed || action == Replaced || action == WrongType ||
                             action == LogFailure || action == WriteFailure;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, [&] {
            auto *modal = QApplication::activeModalWidget();
            if (auto *picker = qobject_cast<QFileDialog *>(modal)) {
                if (selected) {
                    picker->reject();
                    return;
                }
                const auto suggested = QFileInfo(picker->selectedFiles().value(0)).fileName();
                picker->setDirectory(root);
                picker->selectFile(path);
                if (auto *name = picker->findChild<QLineEdit *>("fileNameEdit"))
                    name->setText(filename);
                selected = suggested.startsWith("本地日志_") && picker->selectedFiles().value(0) == path;
                if (action == DenyBefore)
                    store.permissions = 0;
                auto *buttons = picker->findChild<QDialogButtonBox *>();
                auto *save = buttons ? buttons->button(QDialogButtonBox::Save) : nullptr;
                if (save && save->isVisible() && save->isEnabled())
                    save->click();
                else
                    picker->reject();
                return;
            }
            auto *box = qobject_cast<QMessageBox *>(modal);
            if (!box)
                return;
            if (box->objectName() != "journalOpenResult") {
                const QString expected = changed                                         ? "权限变化"
                                         : action == LogFailure                          ? "操作记录失败"
                                         : action == WrongType || action == WriteFailure ? "输出失败"
                                                                                         : "打开失败";
                warned = (box->windowTitle().isEmpty() || box->windowTitle() == expected) &&
                         box->icon() == QMessageBox::Warning;
                if (changed)
                    warned &= box->text().contains("日志权限已变化");
                if (action == Removed)
                    warned &= box->grab().save(out.filePath("journal-open-failed.png"));
                box->accept();
                return;
            }
            auto *ok = box->button(QMessageBox::Ok);
            auto *back = box->button(QMessageBox::Cancel);
            asked = box->icon() == QMessageBox::Question &&
                    box->text() == "导出本地日志成功, 确定现在就打开吗?" && ok && back && ok->isVisible() &&
                    back->isVisible() && QFileInfo(path).size() > 0 && issued() == prior + 1;
            if (filename.startsWith("filtered-log."))
                asked &= box->grab().save(out.filePath("journal-open-" + QFileInfo(path).suffix() + ".png"));
            if (action == Removed)
                asked &= QFile::remove(path);
            if (action == Replaced) {
                QFile replacement(path);
                asked &= replacement.open(QIODevice::ReadWrite) && replacement.write("modified") == 8;
            }
            if (action == DenyAfter)
                store.permissions = 0;
            if (action == WrongUser)
                store.operatorName = "其他值班员";
            if (action == Close || !asked)
                box->reject();
            else
                (action == Cancel ? back : ok)->click();
        });
        timer.start(35);
        bool ok = click(key);
        timer.stop();
        store.permissions = 127;
        store.operatorName = "值班乙";
        if (!ok || !selected || asked != logged || warned != warning || issued() != prior + int(logged) ||
            QFileInfo::exists(path) != (wrote && action != Removed) ||
            opened.size() != launches + int(action == Open) ||
            (action == Open && opened.last() != QUrl::fromLocalFile(path))) {
            qWarning() << "EXPORT" << action << filename << ok << selected << asked << logged << warned
                       << warning << issued() << prior << QFileInfo::exists(path) << wrote << opened.size()
                       << launches;
            return false;
        }
        if (!filename.startsWith("filtered-log."))
            return true;
        QFile::remove(out.filePath(filename));
        return QFile::copy(path, out.filePath(filename));
    };
    LOG_CHECK(exportFile("journalXlsx", "filtered-log.xls", Open));
    LOG_CHECK(exportFile("journalXlsx", "filtered-log.xlsx", Cancel));
    LOG_CHECK(exportFile("journalPdf", "filtered-log.pdf", Open));
    LOG_CHECK(exportFile("journalPdf", "cancel.pdf", Cancel));
    LOG_CHECK(exportFile("journalXlsx", "cancel.xls", Cancel));
    LOG_CHECK(exportFile("journalXlsx", "close.xls", Close));
    LOG_CHECK(exportFile("journalXlsx", "unavailable.xls", Removed));
    LOG_CHECK(exportFile("journalPdf", "changed.pdf", Replaced));
    LOG_CHECK(exportFile("journalXlsx", "no-log-access.xls", DenyAfter));
    LOG_CHECK(exportFile("journalPdf", "new-user.pdf", WrongUser));
    LOG_CHECK(exportFile("journalPdf", "deny-before.pdf", DenyBefore));
    LOG_CHECK(exportFile("journalPdf", "wrong.xls", WrongType));
    LOG_CHECK(add.exec(
        "CREATE TRIGGER stop_export BEFORE INSERT ON diary BEGIN SELECT RAISE(ABORT,'blocked'); END"));
    LOG_CHECK(exportFile("journalPdf", "no-audit.pdf", LogFailure));
    LOG_CHECK(add.exec("DROP TRIGGER stop_export"));
    LOG_CHECK(add.exec("UPDATE diary SET note=printf('%032768d',1) WHERE id=4"));
    LOG_CHECK(exportFile("journalXlsx", "oversize.xls", WriteFailure));
    LOG_CHECK(add.exec("UPDATE diary SET note='验收记录 03' WHERE id=4"));
    LOG_CHECK(audit("导出本地日志") == 10);
    QFile xml(out.filePath("filtered-log.xls"));
    LOG_CHECK(xml.open(QIODevice::ReadOnly));
    QXmlStreamReader reader(&xml);
    QList<QStringList> data;
    QList<int> widths;
    bool landscape = false, titleHeight = false, defaultHeight = false;
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement())
            continue;
        if (reader.name() == QStringLiteral("Column"))
            widths << reader.attributes().value("ss:Width").toInt();
        if (reader.name() == QStringLiteral("Table"))
            defaultHeight = reader.attributes().value("ss:DefaultRowHeight") == QStringLiteral("18");
        if (reader.name() == QStringLiteral("Layout"))
            landscape = reader.attributes().value("x:Orientation") == QStringLiteral("Landscape");
        if (reader.name() == QStringLiteral("Row")) {
            if (data.isEmpty())
                titleHeight = reader.attributes().value("ss:Height") == QStringLiteral("22");
            data.append(QStringList{});
        }
        if (reader.name() == QStringLiteral("Cell"))
            LOG_CHECK(!reader.attributes().hasAttribute("ss:Formula"));
        if (reader.name() == QStringLiteral("Data")) {
            LOG_CHECK(!data.isEmpty());
            const bool number = data.size() > 2 && (data.last().size() == 0 || data.last().size() == 3);
            LOG_CHECK(reader.attributes().value("ss:Type") ==
                      (number ? QStringLiteral("Number") : QStringLiteral("String")));
            data.last().append(reader.readElementText());
        }
    }
    const QStringList titles{"序号", "时间", "用户", "通道", "类型", "内容", "备注"};
    LOG_CHECK(!reader.hasError() && data.size() == 65 && data.at(0).value(0) == "本地日志" &&
              data.at(1) == titles && data.at(2).value(0) == "64" && data.last().value(0) == "2" &&
              data.at(63).value(5).startsWith("=SUM(1,2) <&> \"%1\"\n换行") && data.at(2).value(3) == "2" &&
              data.at(2).value(6).isEmpty());
    LOG_CHECK((widths == QList<int>{60, 160, 120, 100, 100, 400, 90}) && landscape && titleHeight &&
              defaultHeight && data.last().value(3) == "0");
    bool multiPage = false;
    QObject guard;
    QTimer::singleShot(70, &guard, [&] {
        auto *dialog = qobject_cast<QPrintPreviewDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto *widget = dialog->findChild<QPrintPreviewWidget *>();
        multiPage = dialog->windowTitle().contains("本地日志") && widget && widget->pageCount() > 1 &&
                    dialog->grab().save(out.filePath("journal-pages.png"));
        dialog->reject();
    });
    LOG_CHECK(click("journalPrint") && multiPage && audit("打印本地日志") == 1);
    LOG_CHECK(click("journalMore") && mode->isVisible());
    mode->setCurrentIndex(1);
    LOG_CHECK(!table->isColumnHidden(4) && table->item(0, 1)->text() == "设备控制" &&
              page.grab().save(out.filePath("journal-extended.png")));
    bool cancelled = false;
    QTimer::singleShot(40, &guard, [&] {
        if (auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
            cancelled = true;
            picker->reject();
        }
    });
    LOG_CHECK(click("journalXlsx") && cancelled && audit("导出本地日志") == 10);
    mode->setCurrentIndex(0);
    LOG_CHECK(click("journalReset") && table->item(0, 3)->text() == "打印本地日志");
    LOG_CHECK(exportFile("journalXlsx", "history.xls", Open));
    QFile history(QDir(root).filePath("history.xls"));
    LOG_CHECK(history.open(QIODevice::ReadOnly));
    const auto bytes = history.readAll();
    LOG_CHECK(bytes.count("导出本地日志") == 10 && bytes.count("打印本地日志") == 1 &&
              audit("导出本地日志") == 11 && table->item(0, 3)->text() == "导出本地日志" &&
              table->item(0, 6)->text() == "值班乙");
    QFile::remove(out.filePath("journal-history.xls"));
    LOG_CHECK(QFile::copy(history.fileName(), out.filePath("journal-history.xls")));
    qInfo() << "PASS journal opening via intercepted file URL, cancel, replacement, errors, permissions, "
               "export and preview audit";
    for (const auto format : {journal::Output::Print, journal::Output::Pdf, journal::Output::Excel}) {
        const int warning = format == journal::Output::Excel ? 10000 : 500;
        LOG_CHECK(journal::allowCount(&page, format, warning));
        for (int n : {warning + 1, warning * 10, warning * 10 + 1}) {
            bool checked = false;
            QTimer::singleShot(20, &guard, [&] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                if (!box)
                    return;
                auto answer = n > warning * 10   ? QMessageBox::Ok
                              : n == warning + 1 ? QMessageBox::No
                                                 : QMessageBox::Yes;
                if (auto *b = box->button(answer)) {
                    checked = true;
                    b->click();
                } else
                    box->reject();
            });
            LOG_CHECK(journal::allowCount(&page, format, n) == (n == warning * 10) && checked);
        }
    }
    qInfo() << "PASS six visible and seven exported log fields, cross-year bounds, full pagination, XLS "
               "as text, XLSX, PDF, print preview, cancellation and count limits";
#undef LOG_CHECK
    return true;
}
