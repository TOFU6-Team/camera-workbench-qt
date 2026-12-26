#pragma once

// Included after the session harness. These captures are independent byte vectors,
// not generated from the implementation under test.
template <class Expect, class Send>
bool factoryDefaultsChecks(DevicePage &page, QTcpSocket *peer, Expect expect, Send send,
                           const QString &dest) {
#define VERIFY_FACTORY(expr)                                                                                 \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            qCritical() << "Factory defaults failed" << __LINE__ << #expr << result->text();                 \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
    auto *result = page.findChild<QLabel *>("deviceMaintenanceResult");
    auto *choice = page.findChild<QComboBox *>("deviceRestoreItem");
    auto *submit = page.findChild<QPushButton *>("btnRestoreFactory");
    auto *trial = page.findChild<QPushButton *>("deviceDefaultsTrial");
    auto *stop = page.findChild<QPushButton *>("deviceDefaultsStop");
    if (!choice || !submit || !trial || !stop || !result || !peer)
        return false;
    auto *speed = page.findChild<QSpinBox *>("devicePtzSpeed");
    VERIFY_FACTORY(speed && speed->maximum() >= 9);
    speed->setValue(9);
    choice->setCurrentIndex(choice->findData(-1));
    VERIFY_FACTORY(choice->currentIndex() >= 0 && submit->isEnabled() && trial->isEnabled() &&
                   !stop->isEnabled());
    const QList<QPair<int, QByteArray>> reads{{0x0D08, "00010203043700"},
                                              {0x0B11, "000000001800200007001b00010000"},
                                              {0x0B0D, "002837330f5002010000000000"},
                                              {0x0B23, "0001"},
                                              {0x0B20, "0010"},
                                              {0x0B27, "0001"},
                                              {0x0B1E, "0025"}};
    struct Write {
        int code;
        QByteArray payload;
        int verify;
        QByteArray returned;
    };
    const QList<Write> steps{
        {0x0D09, "0203041101", 0x0D08, "00010203041100"},
        {0x0B12, "0000001400140005001e00000000", 0x0B11, "000000001400140005001e00000000"},
        {0x0B0E, "5032330a6400000000000000", 0x0B0D, "005032330a6400000000000000"},
        {0x0B24, "00", 0x0B23, "0000"},
        {0x0D0C, "01ff011300000014", 0, {}},
        {0x0B1B, "00", 0x0B20, "0000"},
        {0x0D0C, "01ff011500010017", 0, {}},
        {0x0D0C, "01ff01160104001c", 0, {}},
        {0x0D0C, "01ff01120800001b", 0, {}},
        {0x0B28, "00", 0x0B27, "0000"},
        {0x0D0C, "018101043802ff", 0, {}},
        {0x0B1F, "03", 0x0B1E, "0023"}};
    auto query = [&](int code) { return expect(code, code == 0x0D08 ? QByteArray(1, 1) : QByteArray()); };
    auto finished = [&] {
        return waitFor([&] { return submit->isEnabled() && !stop->isEnabled(); }) && !controlBytes(peer);
    };
    QElapsedTimer timer;
    auto review = [&](bool simulated, bool approve, bool revoke = false) {
        timer.invalidate();
        bool opened = false, valid = false;
        QTimer answer;
        QObject::connect(&answer, &QTimer::timeout, &page, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            opened = true;
            valid = box->objectName() == "factoryDefaultsReview" &&
                    box->defaultButton() == box->button(QMessageBox::Cancel) &&
                    box->text().contains(simulated ? "仅使用模拟读数" : "127.0.0.1") &&
                    box->text().contains("7 项读回") && box->text().contains("5 项仅核对应答") &&
                    box->detailedText().contains("0B1F") && box->detailedText().contains("0D09") &&
                    box->detailedText().count("→") == 12;
            if (!dest.isEmpty() && !approve)
                valid = valid && box->grab().save(QDir(dest).filePath(simulated ? "factory-sim.png"
                                                                                : "factory-review.png"));
            auto *details = box->findChild<QAbstractButton *>("factoryDetails");
            if (!details || !details->isVisible() || details->text() != "展开详情")
                valid = false;
            else {
                details->click();
                QCoreApplication::sendPostedEvents(details, QEvent::MetaCall);
                valid = valid && details->text() == "收起详情";
                if (valid && !dest.isEmpty() && !simulated && !approve)
                    valid = box->grab().save(QDir(dest).filePath("factory-details.png"));
                details->click();
                QCoreApplication::sendPostedEvents(details, QEvent::MetaCall);
                valid = valid && details->text() == "展开详情";
            }
            if (revoke)
                page.setMaintenanceAdmin(false);
            // The 50 ms delay starts as exec() returns. waitFor() may still be
            // processing events or sleeping when the dialog has already closed.
            QObject::connect(box, &QDialog::finished, &answer, [&](int outcome) {
                if (outcome == QMessageBox::Yes)
                    timer.start();
            });
            box->button(approve ? QMessageBox::Yes : QMessageBox::Cancel)->click();
        });
        answer.start(15);
        (simulated ? trial : submit)->click();
        VERIFY_FACTORY(!submit->isEnabled() && !trial->isEnabled() && stop->isEnabled());
        if (!simulated)
            for (const auto &entry : reads) {
                VERIFY_FACTORY(query(entry.first));
                send(entry.first, QByteArray::fromHex(entry.second));
            }
        VERIFY_FACTORY(waitFor([&] { return opened; }) && valid);
        return true;
    };
    VERIFY_FACTORY(review(true, false) && finished());
    VERIFY_FACTORY(review(true, true) && finished() && result->text().contains("本机演练") &&
                   result->text().contains("读回一致 7 项"));
    VERIFY_FACTORY(review(false, false) && finished() && result->text().contains("未写入"));
    VERIFY_FACTORY(review(false, true, true) && !submit->isEnabled() && !controlBytes(peer));
    page.setMaintenanceAdmin(true);
    VERIFY_FACTORY(finished());
    submit->click();
    VERIFY_FACTORY(query(0x0D08));
    send(0x0D08, QByteArray::fromHex("00010203040000"));
    VERIFY_FACTORY(finished() && result->text().contains("未写入"));
    for (int stage = 0; stage < 4; ++stage) {
        VERIFY_FACTORY(speed->value() == 9);
        VERIFY_FACTORY(review(false, true) && timer.isValid());
        int index = 0;
        for (const auto &step : steps) {
            VERIFY_FACTORY(expect(step.code, QByteArray::fromHex(step.payload)));
            if (stage == 3 && (index == 0 || (index >= 7 && index <= 10)))
                VERIFY_FACTORY(timer.elapsed() >= (index == 0 ? 45 : 94));
            if (stage == 0 && index == 0) {
                send(step.code, QByteArray(1, 1));
                VERIFY_FACTORY(finished() && result->text().contains("应答成功 0 项"));
                break;
            }
            if (stage == 2 && index == 1) {
                stop->click();
                send(step.code, QByteArray(1, 0));
                VERIFY_FACTORY(finished() && result->text().contains("已停止") &&
                               result->text().contains("已提交 2 项"));
                break;
            }
            timer.restart();
            send(step.code, QByteArray(1, 0));
            if (step.verify) {
                VERIFY_FACTORY(query(step.verify));
                if (stage == 1 && index == 0) {
                    send(step.verify, QByteArray::fromHex(reads.first().second));
                    VERIFY_FACTORY(finished() && result->text().contains("读回与发送值不同"));
                    break;
                }
                timer.restart();
                send(step.verify, QByteArray::fromHex(step.returned));
            }
            ++index;
        }
        if (stage == 3)
            VERIFY_FACTORY(index == 12 && finished() && speed->value() == 8 &&
                           result->text().contains("应答成功 12 项") &&
                           result->text().contains("读回一致 7 项"));
    }
    if (!dest.isEmpty())
        VERIFY_FACTORY(page.grab().save(QDir(dest).filePath("factory-finished.png")));
    choice->setCurrentIndex(0);
    qInfo() << "PASS original factory workflow: 7 initial reads, 12 ordered writes, 7 verified and 5 ACK "
               "only, timing, cancel, role change, rejection, stop and isolated rehearsal";
    return true;
#undef VERIFY_FACTORY
}
