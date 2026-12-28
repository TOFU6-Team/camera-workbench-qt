#include "desk/ConsoleStyle.h"
#include "desk/Journal.h"
#include "desk/Operators.h"
#include "desk/Workbench.h"
#include "lab/FrameLab.h"
#include <QtWidgets>

#define CHECK(expr) do { if (!(expr)) { qCritical() << __LINE__ << #expr; return 1; } } while (false)

static bool savePreview(QPushButton *save, const QString &path, const QString &tool) {
    QTimer chooser;
    QElapsedTimer elapsed;
    elapsed.start();
    bool selected = false;
    QObject::connect(&chooser, &QTimer::timeout, &chooser, [&] {
        if (elapsed.elapsed() > 5000)
            qFatal("Timed out saving the frame lab PNG");
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        if (!dialog || !dialog->isVisible() || selected)
            return;
        auto *field = dialog->findChild<QLineEdit *>("fileNameEdit");
        if (!field || dialog->acceptMode() != QFileDialog::AcceptSave)
            qFatal("Missing PNG save field");
        selected = true;
        field->setText(QDir::toNativeSeparators(path));
        QMetaObject::invokeMethod(dialog, "accept");
    });
    chooser.start(30);
    save->click();
    chooser.stop();
    QFile png(path);
    if (!selected || !png.open(QIODevice::ReadOnly))
        return false;
    const auto bytes = png.readAll();
    const auto image = QImage::fromData(bytes, "PNG");
    if (!bytes.endsWith(QByteArray::fromHex("0000000049454e44ae426082")) || image.isNull())
        return false;
    if (tool == "luminance")
        return image.size() == QSize(800, 450) && image.pixel(235, 225) == qRgb(255, 65, 72);
    if (tool == "edges")
        return image.size() == QSize(800, 450) && qGray(image.pixel(451, 180)) == 255 &&
               qGray(image.pixel(452, 180)) == 0;
    return true;
}

static bool inspectCustomMenu(QPushButton *button) {
    if (!button || !button->isEnabled() || !button->isVisible() || !button->menu())
        return false;
    QTimer poll;
    QElapsedTimer elapsed;
    QEventLoop wait;
    bool inspected = false, valid = false;
    elapsed.start();
    QObject::connect(&poll, &QTimer::timeout, &poll, [&] {
        if (elapsed.elapsed() > 5000)
            qFatal("Timed out waiting for the custom model menu");
        auto *menu = button->menu();
        if (!menu->isVisible())
            return;
        QSet<QString> actions;
        for (auto *action : menu->actions())
            if (action->isVisible())
                actions.insert(action->objectName());
        valid = actions.contains("aiSetupCustom") && actions.contains("aiNumpyDemo") &&
                actions.contains("aiRestoreCustom");
        inspected = true;
        menu->close();
        wait.quit();
    });
    poll.start(25);
    button->click();
    if (!inspected)
        wait.exec();
    return valid && !button->menu()->isVisible();
}

int main(int argc, char **argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    QTemporaryDir dir;
    CHECK(dir.isValid());
    app.setOrganizationName("TofuTests");
    app.setApplicationName("FrameExtensions");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    app.setStyle(QStyleFactory::create("Fusion"));
    console::theme();
    QImage test(4, 3, QImage::Format_RGB32);
    test.fill(Qt::black);
    test.setPixel(1, 1, qRgb(255, 255, 255));
    QSet<QString> ids;
    for (const auto &entry : lab::tools()) {
        CHECK(!ids.contains(entry.id) && !entry.tool.title.isEmpty() && entry.tool.process);
        ids.insert(entry.id);
        CHECK(entry.tool.initial >= 0 && entry.tool.initial <= 255);
        if (entry.id == "luminance") {
            const auto output = entry.tool.process(test, 235);
            CHECK(output.pixel(1, 1) == qRgb(255, 65, 72) && output.pixel(0, 1) == test.pixel(0, 1));
        } else if (entry.id == "edges") {
            const auto output = entry.tool.process(test, 32);
            CHECK(qGray(output.pixel(1, 1)) == 255 && qGray(output.pixel(3, 2)) == 0);
        }
    }
    CHECK(test.pixel(1, 1) == qRgb(255, 255, 255));
    Store store(dir.filePath("temp.sqlite"));
    CHECK(store.error.isEmpty());
    Workbench window(store, 2, true);
    window.show();
    QApplication::processEvents();
    CHECK(!window.findChild<Journal *>() && !window.findChild<Operators *>());
    CHECK(!window.findChild<QWidget *>("serialSettings"));
    auto click = [&](const QString &id) {
        auto *button = window.findChild<QAbstractButton *>(id);
        if (!button || !button->isEnabled() || !button->isVisible())
            return false;
        button->click();
        QApplication::processEvents();
        return true;
    };
#ifdef Q_OS_WIN
    CHECK(click("tofuReturnHome") && !window.findChild<Journal *>());
#endif
    CHECK(click("goto日志查询") && window.findChildren<Journal *>().size() == 1);
    CHECK(click("goto系统设置"));
    bool worked = false;
    QTimer::singleShot(40, &window, [&] {
        auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!d)
            qFatal("Missing extension dialog");
        auto *tools = d->findChild<QComboBox *>("labTool");
        auto *value = d->findChild<QSpinBox *>("labValue");
        auto *run = d->findChild<QPushButton *>("labRun");
        auto *save = d->findChild<QPushButton *>("labSave");
        auto *status = d->findChild<QLabel *>("labStatus");
        worked = tools && value && run && save && status && tools->count() == ids.size();
        for (int i = 0; worked && i < tools->count(); ++i) {
            tools->setCurrentIndex(i);
            value->setValue((value->value() + 1) % 256);
            worked &= !save->isEnabled();
            run->click();
            worked &= save->isEnabled() && status->text().startsWith(tools->currentData().toString());
        }
        if (worked && tools->count() > 0)
            worked = savePreview(save, dir.filePath("图像扩展结果.png"), tools->currentData().toString());
        if (worked && !qEnvironmentVariableIsEmpty("TOFU_LAB_CAPTURE"))
            worked = d->grab().save(qEnvironmentVariable("TOFU_LAB_CAPTURE"));
        d->accept();
    });
    CHECK(click("openFrameLab") && worked);
    CHECK(click("goto本地识别"));
    CHECK(inspectCustomMenu(window.findChild<QPushButton *>("aiCustom")));
    CHECK(click("goto目标与告警") && window.findChildren<Journal *>().size() == 2);
    CHECK(click("goto其他设置") && window.findChild<QWidget *>("serialSettings"));
    CHECK(click("goto用户管理") && window.findChild<Operators *>());
    CHECK(click("goto目标与告警") && window.findChildren<Journal *>().size() == 2);
    qInfo() << "PASS 48M deferred pages, frame tools, PNG export and custom model menu" << ids;
    return 0;
}
