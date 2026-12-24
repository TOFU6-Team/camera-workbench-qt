#pragma once
#include "desk/JournalOutput.h"
#include <QPrintPreviewDialog>
#include <QPrintPreviewWidget>
#include <QXmlStreamReader>

// Exercise both report layouts through the real log page and native Qt dialogs.
// The fixture spans a year boundary, three display pages and a partly filled last page.
static bool checkLocalReports(const QString &root, QDir out) {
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
        add.bindValue(4, 2);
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
    LOG_CHECK(!start->isEnabled() && !end->isEnabled() && click("useUntil") && start->isEnabled());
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
    auto exportFile = [&](QString key, QString filename) {
        const auto path = QDir(root).filePath(filename);
        bool selected = false;
        QObject guard;
        QTimer::singleShot(35, &guard, [&] {
            auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!picker)
                return;
            const auto suggested = QFileInfo(picker->selectedFiles().value(0)).fileName();
            selected = suggested.startsWith("本地日志_");
            picker->setDirectory(root);
            picker->selectFile(path);
            if (auto *name = picker->findChild<QLineEdit *>("fileNameEdit"))
                name->setText(filename);
            QMetaObject::invokeMethod(picker, "accept");
            if (picker->isVisible())
                picker->reject();
        });
        if (!click(key) || !selected || !QFileInfo::exists(path))
            return false;
        QFile::remove(out.filePath(filename));
        return QFile::copy(path, out.filePath(filename));
    };
    LOG_CHECK(exportFile("journalXlsx", "filtered-log.xls"));
    LOG_CHECK(exportFile("journalXlsx", "filtered-log.xlsx"));
    LOG_CHECK(exportFile("journalPdf", "filtered-log.pdf"));
    QFile xml(out.filePath("filtered-log.xls"));
    LOG_CHECK(xml.open(QIODevice::ReadOnly));
    QXmlStreamReader reader(&xml);
    QList<QStringList> data;
    while (!reader.atEnd()) {
        reader.readNext();
        if (!reader.isStartElement())
            continue;
        if (reader.name() == QStringLiteral("Row"))
            data.append(QStringList{});
        if (reader.name() == QStringLiteral("Cell"))
            LOG_CHECK(!reader.attributes().hasAttribute("ss:Formula"));
        if (reader.name() == QStringLiteral("Data")) {
            LOG_CHECK(!data.isEmpty() && reader.attributes().value("ss:Type") == QStringLiteral("String"));
            data.last().append(reader.readElementText());
        }
    }
    const QStringList titles{"序号", "时间", "用户", "通道", "类型", "内容", "备注"};
    LOG_CHECK(!reader.hasError() && data.size() == 65 && data.at(0).value(0) == "本地日志" &&
              data.at(1) == titles && data.at(2).value(0) == "64" && data.last().value(0) == "2" &&
              data.at(63).value(5).startsWith("=SUM(1,2) <&> \"%1\"\n换行") && data.at(2).value(3) == "2" &&
              data.at(2).value(6).isEmpty());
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
    LOG_CHECK(click("journalPrint") && multiPage);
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
    LOG_CHECK(click("journalXlsx") && cancelled);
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
