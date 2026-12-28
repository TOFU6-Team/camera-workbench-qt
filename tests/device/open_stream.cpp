#include "desk/Workbench.h"
#include "video/VideoPage.h"
#include "video/VideoDrop.h"
#include <QtNetwork>

#define EXPECT(test)                                                                                         \
    do {                                                                                                     \
        if (!(test)) {                                                                                       \
            qCritical() << "Failed" << __LINE__ << #test;                                                    \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QTemporaryDir folder;
    EXPECT(folder.isValid());
    QStandardPaths::setTestModeEnabled(true);
    app.setOrganizationName("TOFU6Tests");
    app.setApplicationName("DoubleClick");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());
    Store store(folder.filePath("fleet.db"));
    QTcpServer media;
    EXPECT(media.listen(QHostAddress::LocalHost));
    Profile ipc;
    ipc.kind = "IPC";
    ipc.name = "双击接入测试";
    ipc.ip = "127.0.0.1";
    ipc.main = QString("http://127.0.0.1:%1/main").arg(media.serverPort());
    ipc.sub = QString("http://127.0.0.1:%1/sub").arg(media.serverPort());
    EXPECT(store.save(ipc));
    const auto prefix = QString("access/profile-%1/").arg(store.profiles().first().id);
    for (const auto &key : QStringList{"control", "data", "retry"})
        QSettings().setValue(prefix + key, false);
    Workbench w(store, 0, true);
    w.show();
    app.processEvents();
    auto *page = w.findChild<VideoPage *>();
    auto *list = w.findChild<QTreeWidget *>("deviceTree");
    EXPECT(page && list && list->isVisible());
    const auto rows = list->findItems(ipc.name, Qt::MatchContains | Qt::MatchRecursive);
    EXPECT(rows.size() == 1);
    list->setCurrentItem(rows.first());
    auto open = [&](int policy, int stream) {
        w.findChild<QComboBox *>("desktop/openPolicy")->setCurrentIndex(policy);
        w.findChild<QComboBox *>("desktop/stream")->setCurrentIndex(stream);
        const auto matches = list->findItems(ipc.name, Qt::MatchContains | Qt::MatchRecursive);
        if (matches.isEmpty())
            return;
        list->itemDoubleClicked(matches.first(), 0);
        qInfo() << "requested" << policy << stream << QSettings().value("desktop/openPolicy") << "selected"
                << page->selectedChannel() << w.statusBar()->currentMessage();
    };
    auto request = [&](QByteArray path) {
        QElapsedTimer wait;
        wait.start();
        while (!media.hasPendingConnections() && wait.elapsed() < 3000) {
            app.processEvents(QEventLoop::AllEvents, 20);
            QThread::msleep(5);
        }
        if (!media.hasPendingConnections())
            return false;
        auto *client = media.nextPendingConnection();
        if (!client)
            return false;
        while (!client->canReadLine())
            if (!client->waitForReadyRead(2000))
                return false;
        auto bytes = client->readLine();
        qInfo() << bytes.trimmed() << "channel" << page->selectedChannel();
        return bytes.startsWith("GET /" + path + " HTTP/");
    };
    page->selectChannel(3);
    open(1, 2);
    EXPECT(page->selectedChannel() == 1 && request("sub"));
    open(0, 0);
    EXPECT(page->selectedChannel() == 2 && request("main") && !page->channelIdle(1));
    auto confirm = [&](QMessageBox::StandardButton choice) {
        bool answered = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &w, [&] {
            auto *m = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (m && m->button(choice)) {
                answered = true;
                m->button(choice)->click();
            }
        });
        timer.start(25);
        open(2, 2);
        return answered;
    };
    const auto original = page->selectedGeneration();
    EXPECT(confirm(QMessageBox::Cancel) && original == page->selectedGeneration());
    EXPECT(confirm(QMessageBox::Yes) && page->selectedChannel() == 2 && request("sub"));
    EXPECT(original != page->selectedGeneration() && !page->channelIdle(1));
    page->stopAll();
    page->selectChannel(4);
    open(0, 1);
    EXPECT(page->selectedChannel() == 4 && request("main"));
    page->stopAll();
#ifdef Q_OS_WIN
    // Use the actual Windows device tree and the opposite global preference.
    // A stream row must select the configured URL, including after a refresh.
    auto camera = [&]() {
        return list->findItems(ipc.name, Qt::MatchContains | Qt::MatchRecursive).value(0);
    };
    EXPECT(camera() && camera()->childCount() == 2 && camera()->isExpanded() &&
           !list->expandsOnDoubleClick());
    auto *group = camera()->parent();
    EXPECT(group && group->isExpanded());
    list->itemDoubleClicked(group, 0);
    EXPECT(!group->isExpanded());
    list->itemDoubleClicked(group, 0);
    EXPECT(group->isExpanded());
    const int id = store.profiles().first().id;
    for (int stream : {0, 1}) {
        w.findChild<QComboBox *>("desktop/stream")->setCurrentIndex(stream ? 1 : 2);
        auto *row = camera()->child(stream);
        EXPECT(row && row->text(0) == (stream ? "子码流" : "主码流") &&
               row->data(0, Qt::UserRole).toInt() == id);
        list->setCurrentItem(row);
        store.devicesChanged();
        EXPECT(camera() && camera()->isExpanded() && list->currentItem() == camera()->child(stream));
        int choice = -1;
        std::unique_ptr<QMimeData> mime(list->model()->mimeData({list->currentIndex()}));
        EXPECT(media::droppedProfile(page, list, mime.get(), &choice) == id && choice == stream);
        page->selectChannel(1);
        list->itemDoubleClicked(list->currentItem(), 0);
        EXPECT(page->selectedChannel() == 1 && request(stream ? "sub" : "main"));
        page->stopAll();
    }
    list->setCurrentItem(camera());
    int choice = 1;
    std::unique_ptr<QMimeData> mime(list->model()->mimeData({list->currentIndex()}));
    EXPECT(media::droppedProfile(page, list, mime.get(), &choice) == id && choice == -1);
    list->itemDoubleClicked(camera(), 0);
    EXPECT(camera() && camera()->isExpanded() && request("main"));
    page->stopAll();
    qInfo() << "PASS Windows camera and main/substream tree rows, drag choice and explicit HTTP paths";
#endif
    w.close();
    return 0;
}
