#pragma once

#include <QtWidgets>

// Called by the same monitor before login and again with an authenticated loopback peer.
inline bool checkQuerySimulation(QWidget *panel, bool online) {
#define CHECK_ECHO(expr)                                                                                     \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qWarning() << "Local query check failed" << __LINE__ << #expr;                                   \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
    auto *open = panel->findChild<QPushButton *>("cameraDiagnostics");
    auto *dialog = panel->findChild<QDialog *>("cameraQueries");
    CHECK_ECHO(open && open->isEnabled() && dialog);
    if (!dialog->isVisible())
        open->click();
    QCoreApplication::processEvents();
    auto *target = dialog->findChild<QComboBox *>("cameraSimulationTarget");
    auto *input = dialog->findChild<QLineEdit *>("cameraSimulationInput");
    auto *send = dialog->findChild<QPushButton *>("cameraSimulationSend");
    auto *result = dialog->findChild<QLineEdit *>("cameraSimulationResult");
    auto *clear = dialog->findChild<QPushButton *>("cameraSimulationClear");
    auto *label = dialog->findChild<QLabel *>("cameraSimulationLabel");
    auto *error = dialog->findChild<QLabel *>("cameraSimulationError");
    auto *actual = dialog->findChild<QLineEdit *>("cameraQueryResult");
    CHECK_ECHO(dialog->isVisible() && target && input && send && result && clear && label && error && actual);
    CHECK_ECHO(target->count() == 2 && target->itemText(0) == "透传云台指令" &&
               target->itemText(1) == "透传相机指令" && result->isReadOnly());
    if (!online)
        CHECK_ECHO(target->currentIndex() == 0);
    for (int row = 0; row < 4; ++row) {
        auto *fixed = dialog->findChild<QPushButton *>("cameraQuery" + QString::number(row));
        CHECK_ECHO(fixed && fixed->isEnabled() == online);
        if (!online)
            fixed->click();
    }
    const auto before = actual->text();
    target->setCurrentIndex(0);
    input->setText(" aB\tC0 00 ");
    send->click();
    CHECK_ECHO(send->isVisible() && !error->isVisible() && result->text() == "AB C0 00" &&
               label->text() == "云台回显");
    target->setCurrentIndex(1);
    CHECK_ECHO(label->text() == "云台回显" && result->text() == "AB C0 00");
    for (const auto &bad : QStringList{"", "  ", "abc", "gg", "00zz00", "0xAB"}) {
        input->setText(bad);
        send->click();
        CHECK_ECHO(error->isVisible() && result->text() == "AB C0 00" && label->text() == "云台回显");
    }
    input->setText("01 fE");
    send->click();
    CHECK_ECHO(!error->isVisible() && result->text() == "01 FE" && label->text() == "相机回显");
    const auto dest = qEnvironmentVariable("CAMERA_UI_OUTPUT");
    if (!dest.isEmpty()) {
        QDir().mkpath(dest);
        CHECK_ECHO(
            dialog->grab().save(QDir(dest).filePath(online ? "query-online.png" : "query-offline.png")));
    }
    clear->click();
    CHECK_ECHO(result->text().isEmpty() && input->text() == "01 fE" && target->currentIndex() == 1);
    CHECK_ECHO(actual->text() == before && label->text() == "模拟接收");
    if (!online) {
        auto *preview = dialog->findChild<QPushButton *>("cameraToProtocol");
        CHECK_ECHO(preview && preview->isVisible());
        preview->click();
        CHECK_ECHO(!dialog->isVisible() && result->text().isEmpty());
    }
    qInfo() << "PASS local PTZ/camera echo, validation and clear. Logged in" << online;
    return true;
#undef CHECK_ECHO
}
