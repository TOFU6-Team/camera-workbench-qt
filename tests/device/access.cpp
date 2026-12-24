#include "desk/CredentialStore.h"
#include "desk/Access.h"
#include <QtWidgets>

namespace {
bool toggle(QCheckBox *box, bool expected) {
    if (!box || !box->isVisible() || !box->isEnabled() || box->isChecked() == expected)
        return false;
    box->click();
    return box->isChecked() == expected;
}

// The native Mac option is deliberately hidden in test mode. Open the actual
// dialog and cancel the draft without ever submitting credentials.
bool cancelDraft(QDialog *dialog) {
    auto *user = dialog->findChild<QLineEdit *>("accessUser");
    auto *remember = dialog->findChild<QCheckBox *>("accessKeychain");
    auto *boot = dialog->findChild<QCheckBox *>("accessStartup");
    auto *buttons = dialog->findChild<QDialogButtonBox *>();
    auto *cancel = buttons ? buttons->button(QDialogButtonBox::Cancel) : nullptr;
    if (!user || !remember || !cancel || !cancel->isVisible() || !cancel->isEnabled() ||
        !toggle(boot, true) || remember->isVisible())
        return false;
    user->setText("temporary-user");
    if (vault::supported()) {
        if (!toggle(remember, true) || !toggle(remember, false))
            return false;
        user->clear();
        if (remember->isVisible())
            return false;
    } else if (remember->isVisible() || boot->isChecked() || boot->isEnabled())
        return false;
    cancel->click();
    return !dialog->isVisible() && dialog->result() == QDialog::Rejected;
}

bool saveAnonymous(QDialog *dialog) {
    auto box = [dialog](const char *name) { return dialog->findChild<QCheckBox *>(name); };
    auto *ip = dialog->findChild<QLineEdit *>("accessIp");
    auto *control = dialog->findChild<QSpinBox *>("accessControlPort");
    auto *data = dialog->findChild<QSpinBox *>("accessDataPort");
    auto *stream = dialog->findChild<QComboBox *>("accessStream");
    auto *submit = dialog->findChild<QPushButton *>("accessConnect");
    auto *boot = box("accessStartup"), *shared = box("accessShared");
    if (!ip || !control || !data || !stream || !submit || !submit->isVisible() ||
        !submit->isEnabled() || !toggle(boot, true) || !toggle(box("accessSave"), false) ||
        boot->isEnabled() || boot->isChecked() || !toggle(box("accessSave"), true) ||
        !toggle(boot, true) || !toggle(box("accessRetry"), false) || !toggle(shared, false) ||
        !toggle(box("accessControl"), false) || control->isEnabled() ||
        !toggle(box("accessData"), false) || data->isEnabled() || !toggle(box("accessVideo"), false) ||
        stream->isEnabled() || shared->isEnabled())
        return false;
    ip->setText("127.0.0.1");
    submit->click();
    bool warning = false;
    for (auto *label : dialog->findChildren<QLabel *>())
        warning |= label->isVisible() && label->text() == "至少选择一项接入服务";
    if (!warning || !dialog->isVisible() || !toggle(box("accessControl"), true) ||
        !control->isEnabled() || !toggle(box("accessVideo"), true) || !stream->isEnabled() ||
        !shared->isEnabled() || shared->isChecked())
        return false;
    submit->click();
    return dialog->result() == QDialog::Accepted;
}
} // namespace

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir dir;
    if (!dir.isValid())
        return 1;
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("Access");
    const QByteArray response =
        R"(<Envelope><Header><RelatesTo>urn:uuid:example</RelatesTo></Header><Body><ProbeMatches><ProbeMatch><XAddrs>http://127.0.0.1:8020/onvif/device_service</XAddrs></ProbeMatch></ProbeMatches></Body></Envelope>)";
    auto parse = [](QByteArray packet) {
        return discovery::address(packet, "127.0.0.1", "urn:uuid:example");
    };
    if (parse(response) != QUrl("http://127.0.0.1:8020/onvif/device_service") ||
        !parse(QByteArray(response).replace("127.0.0.1", "127.0.0.2")).isEmpty() ||
        !parse(QByteArray(response).replace("uuid:example", "uuid:other")).isEmpty() ||
        !parse(QByteArray(response).replace("http://", "file://")).isEmpty() ||
        !parse(QByteArray(response).replace("http://", "http://hidden@")).isEmpty() ||
        !parse("<!DOCTYPE request>" + response).isEmpty() || !parse(response.left(150)).isEmpty())
        return 2;
    Store s(dir.filePath("test.sqlite"));
    Access a;
    const auto exercise = [&](bool save) {
        bool ok = false;
        QTimer::singleShot(5, &app, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            ok = dialog->objectName() == "accessDialog" && dialog->isVisible() &&
                 (save ? saveAnonymous(dialog) : cancelDraft(dialog));
            if (!ok)
                dialog->reject();
        });
        const bool accepted = Access::edit(nullptr, s, a, save);
        return ok && accepted == save;
    };
    if (!exercise(false) || !s.profiles().isEmpty() || !QSettings().allKeys().isEmpty() ||
        !a.user.isEmpty() || a.saved || a.startup)
        return 9;
    if (!exercise(true) || !a.startup || !a.saved || a.data || a.retry || a.shared ||
        a.url() != "rtsp://127.0.0.1:554/live/1" || a.device.control != 8888 || a.device.data != 8089)
        return 3;
    Access restored;
    if (!Access::restore(s, restored) || restored.device.id != a.device.id || restored.data ||
        restored.retry || restored.shared || !restored.video || !restored.control || restored.needsLogin())
        return 4;
    s.permissions = 1;
    Access guest = Access::from(a.device);
    if (Access::restore(s, guest))
        return 10;
    bool restricted = false;
    QTimer::singleShot(5, &app, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto *save = dialog->findChild<QCheckBox *>("accessSave");
        auto *boot = dialog->findChild<QCheckBox *>("accessStartup");
        auto *submit = dialog->findChild<QPushButton *>("accessConnect");
        restricted = save && !save->isEnabled() && !save->isChecked() && boot && !boot->isEnabled() &&
                     !boot->isChecked() && submit && submit->isEnabled();
        if (restricted)
            submit->click();
        if (dialog->isVisible())
            dialog->reject();
    });
    if (!Access::edit(nullptr, s, guest, true) || !restricted || guest.saved || guest.startup)
        return 11;
    s.permissions = 127;
    if (!Access::restore(s, restored))
        return 12;
    qInfo() << "PASS monitor-only access uses a temporary session without changing startup credentials";
    restored.sub = true;
    if (restored.url() != "rtsp://127.0.0.1:554/live/2")
        return 5;
    auto p = a.device;
    p.control = 8889;
    if (!s.save(p) || Access::restore(s, restored))
        return 6;
    if (!s.save(a.device) || !Access::restore(s, restored))
        return 7;
    Access::forgetStartup();
    if (Access::restore(s, restored))
        return 8;
    qInfo() << "PASS discovery reply validation, persistent access options, startup endpoint checks, "
               "cancellation";
    return 0;
}
