#pragma once
// Included by session.cpp. No controller is connected. Only simulated telemetry and Qt signals are used.
bool panoramaStripChecks() {
#define PAN_CHECK(x)                                                                                         \
    do {                                                                                                     \
        if (!(x)) {                                                                                          \
            qCritical() << "Panorama test failed" << __LINE__ << #x;                                         \
            return false;                                                                                    \
        }                                                                                                    \
    } while (false)
    auto frame = [](QColor color) {
        QImage image(240, 96, QImage::Format_RGB32);
        image.fill(color);
        return image;
    };
    const auto red = frame(Qt::red), green = frame(Qt::green), blue = frame(Qt::blue),
               amber = frame(QColor(245, 160, 35)), violet = frame(QColor(185, 40, 200));
    PanoramaStrip strip;
    PAN_CHECK(strip.begin(red, 120., true) && !strip.add(blue, 121.) && !strip.add(blue, 0., true));
    PAN_CHECK(strip.add(green, 100.) && strip.add(blue, 200.) && strip.add(amber, 300.));
    PAN_CHECK(strip.image().size() == QSize(720, 96) && strip.image().pixel(20, 12) == amber.pixel(0, 0) &&
              strip.image().pixel(140, 12) == red.pixel(0, 0) &&
              strip.image().pixel(500, 12) == blue.pixel(0, 0));
    PAN_CHECK(strip.detail(.03) == amber && strip.detail(.98) == amber &&
              qAbs(strip.offsetDegrees(.5) - 120.) < .001);
    const auto folder = qEnvironmentVariable("CAMERA_UI_OUTPUT");
    if (!folder.isEmpty())
        PAN_CHECK(QDir().mkpath(folder) && strip.image().save(QDir(folder).filePath("panorama-seam.png")));
    PAN_CHECK(strip.add(amber, 360.) && strip.add(violet, 0., true));
    PAN_CHECK(strip.image().size() == QSize(720, 96) && strip.image().pixel(10, 12) == violet.pixel(0, 0) &&
              strip.detail(.03) == violet && strip.detail(.98) == amber && strip.detail(.68) == blue);
    PAN_CHECK(strip.add(red, 100.) && strip.image().pixel(500, 12) == blue.pixel(0, 0));
    if (!folder.isEmpty())
        PAN_CHECK(strip.image().save(QDir(folder).filePath("panorama-next.png")));
    // A second lap may start a fraction of a degree either side of the original center.
    PAN_CHECK(strip.add(green, -.5, true) && strip.image().pixel(719, 12) == green.pixel(0, 0));
    PAN_CHECK(strip.add(violet, .5, true) && strip.image().pixel(0, 12) == green.pixel(0, 0));
    PAN_CHECK(strip.begin(red, 120., false) && strip.add(green, 100.) && strip.add(blue, 200.) &&
              strip.add(amber, 300.) && strip.image().pixel(20, 12) == red.pixel(0, 0));

    // A deterministic, textured plane observed at known offsets. Positive and
    // negative pose errors should both improve the seam without shifting bearings.
    auto texture = [](int start, int width = 240, int height = 96, int period = 0) {
        QImage tile(width, height, QImage::Format_RGB32);
        for (int y = 0; y < height; ++y) {
            auto *line = reinterpret_cast<QRgb *>(tile.scanLine(y));
            for (int x = 0; x < width; ++x) {
                const int pos = period ? (x + start) % period : x + start;
                quint32 value = quint32(pos) * 2654435761U + quint32(y) * 374761393U;
                value = (value ^ (value >> 13)) * 1274126177U;
                const int intensity = value >> 24;
                line[x] = qRgb(intensity, intensity, intensity);
            }
        }
        return tile;
    };
    const auto first = texture(0);
    auto combine = [&](const QImage &a, const QImage &b) {
        return strip.begin(a, 120., false) && strip.add(b, 60.) && strip.image().width() == 360 &&
               qAbs(strip.offsetDegrees(.5) - 30.) < .001;
    };
    PAN_CHECK(combine(red, blue) && strip.lastSeam().state == PanoramaSeam::Plain && strip.poseColumn(.5));
    PAN_CHECK(combine(first, texture(120)) && strip.lastSeam().state == PanoramaSeam::Aligned &&
              strip.poseColumn(.5));
    for (int shift : {-6, 5}) {
        const auto second = texture(120 - shift);
        PAN_CHECK(combine(first, second) && strip.lastSeam().state == PanoramaSeam::Adjusted &&
                  strip.lastSeam().shift == shift && !strip.poseColumn(.5) && strip.poseColumn(.1) &&
                  strip.poseColumn(.9) && strip.detail(.5) == second);
        int actual = 0, displaced = 0;
        for (int y = 10; y < 90; y += 5) {
            for (int x = 10; x < 60; ++x) {
                const int expected = qGray(first.pixel(120 + x, y));
                actual += qAbs(expected - qGray(strip.image().pixel(120 + x, y)));
                displaced += qAbs(expected - qGray(second.pixel(x, y)));
            }
        }
        PAN_CHECK(actual < displaced / 20 && strip.image().pixel(270, 24) == second.pixel(150, 24));
        if (!folder.isEmpty())
            PAN_CHECK(strip.image().save(QDir(folder).filePath(QString("panorama-shift-%1.png").arg(shift))));
    }
    auto conflict = texture(115);
    {
        QPainter moving(&conflict);
        moving.drawImage(0, 48, texture(125), 0, 48, 240, 48);
    }
    for (const auto &bad : {texture(95), texture(1800), conflict}) {
        PAN_CHECK(combine(first, bad) && strip.lastSeam().state == PanoramaSeam::Uncertain &&
                  strip.lastSeam().shift == 0 && !strip.poseColumn(.5));
    }
    PAN_CHECK(combine(texture(0, 240, 96, 8), texture(115, 240, 96, 8)) &&
              strip.lastSeam().state == PanoramaSeam::Uncertain && !strip.poseColumn(.5));
    PAN_CHECK(combine(first, texture(120)) && strip.poseColumn(.5));
    qInfo() << "PASS panorama seam correction -6/+5 pixels, plain, repeated, inconsistent and out-of-range "
               "samples";

    QLabel thumb;
    Panorama scan(nullptr, &thumb);
    scan.resize(730, 615);
    scan.show();
    scan.setReady(true);
    auto sample = red;
    scan.image = [&] { return sample; };
    auto pose = [&](int heading, int zoom = 1) {
        QByteArray bytes(14, 0);
        qToBigEndian<quint16>(zoom, bytes.data());
        qToBigEndian<qint32>(heading, bytes.data() + 2);
        scan.telemetry(bytes);
    };
    auto *mode = scan.findChild<QComboBox *>("scanMode");
    auto *action = scan.findChild<QComboBox *>("scanClickMode");
    auto *preview = scan.findChild<QLabel *>("scanPreview");
    auto *start = scan.findChild<QPushButton *>("scanStart");
    auto *current = scan.findChild<QPushButton *>("scanCurrent");
    PAN_CHECK(mode && action && preview && start && current);
    mode->setCurrentIndex(0);
    scan.findChild<QDoubleSpinBox *>("scanFov")->setValue(2.);
    auto *arc = scan.findChild<QDoubleSpinBox *>("scanArc");
    arc->setValue(.9);
    int packets = 0;
    QList<int> targets;
    QObject::connect(&scan, &Panorama::startRequested, &scan, [&] { scan.begin(1); });
    QObject::connect(&scan, &Panorama::packet, &scan, [&](const QByteArray &) {
        ++packets;
        QTimer::singleShot(0, &scan, &Panorama::acknowledge);
    });
    QObject::connect(&scan, &Panorama::aimRequested, &scan, [&](int value) { targets.append(value); });
    pose(35950);
    current->click();
    start->click();
    PAN_CHECK(waitFor([&] { return packets == 3; }));
    QCoreApplication::processEvents();
    sample = blue;
    pose(50);
    PAN_CHECK(waitFor([&] { return !scan.running(); }) && scan.canAim() && packets == 4);
    const auto shown = QStyle::alignedRect(Qt::LeftToRight, Qt::AlignCenter, preview->pixmap().size(),
                                           preview->contentsRect());
    auto tap = [&](double fraction) {
        const QPointF pos(shown.left() + shown.width() * fraction, QRectF(shown).center().y());
        QMouseEvent click(QEvent::MouseButtonPress, pos, preview->mapToGlobal(pos), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(preview, &click);
    };
    action->setCurrentIndex(1);
    tap(.4);
    tap(.5);
    tap(.6);
    PAN_CHECK(targets == QList<int>({35970, 0, 30}) && packets == 4);
    tap(.1);
    tap(1.);
    arc->setValue(5.);
    tap(.66); // Offset 0.98° was observed but outside the requested 0.90° sweep.
    pose(50, 2);
    tap(.5);
    PAN_CHECK(targets.size() == 3 && packets == 4);
    action->setCurrentIndex(0);
    bool inspected = false;
    QTimer::singleShot(20, &scan, [&] {
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
            auto *detail = dialog->findChild<QLabel *>("panoramaDetailImage");
            inspected = detail && detail->pixmap().toImage().pixelColor(25, 25) == QColor(Qt::blue);
            dialog->reject();
        }
    });
    tap(.8);
    PAN_CHECK(inspected && targets.size() == 3 && packets == 4);
    // Real Qt click on a corrected seam: the pose is still current, but
    // this bearing must not reach the device confirmation / command path.
    action->setCurrentIndex(1);
    sample = texture(0, 1280, 512);
    pose(50);
    current->click();
    arc->setValue(1.);
    start->click();
    PAN_CHECK(waitFor([&] { return packets == 7; }));
    QCoreApplication::processEvents();
    sample = texture(635, 1280, 512);
    pose(150);
    PAN_CHECK(waitFor([&] { return !scan.running(); }) && scan.canAim() && packets == 8);
    tap(.5);
    PAN_CHECK(targets.size() == 3 && packets == 8 &&
              scan.findChild<QLabel *>("scanStatus")->text().contains("接缝"));
    qInfo() << "PASS panorama seam, next-lap preservation, cross-zero bearing clicks and source detail";
    return true;
#undef PAN_CHECK
}
