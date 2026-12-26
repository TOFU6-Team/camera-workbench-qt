#pragma once
#include "video/VideoChannel.h"

static int checkDirectPreview() {
    // Width 3 forces scanline padding. Pixel bytes include newlines, JPEG markers and a P6 magic.
    const auto frame = QByteArray("P6\n3 2\n255\n") + QByteArray::fromHex("ff000000ff000000ff0affd950360a123456");
    media::RgbPreview input;
    QImage image;
    for (int i = 0; i < frame.size(); ++i) {
        REQUIRE(image.isNull());
        REQUIRE(input.push(QByteArrayView(frame.constData() + i, 1), image));
    }
    REQUIRE(image.size() == QSize(3, 2) && image.format() == QImage::Format_RGB888);
    REQUIRE(image.pixelColor(0, 0) == QColor(255, 0, 0) && image.pixelColor(2, 1) == QColor(18, 52, 86));
    const auto first = image;
    const QByteArray small = QByteArray("P6\n1 1\n255\n") + QByteArray::fromHex("a0b0c0");
    const QByteArray combined = frame + small + frame.left(7);
    REQUIRE(input.push(combined, image));
    REQUIRE(image.size() == QSize(1, 1) && image.pixelColor(0, 0) == QColor(160, 176, 192));
    REQUIRE(input.push(QByteArrayView(frame).sliced(7), image) && image == first);

    for (const QByteArray &bad : {QByteArray("P5\n1 1\n255\n"), QByteArray("P6\n1281 720\n255\n"),
                                  QByteArray("P6\n1280 721\n255\n"), QByteArray("P6\n0 1\n255\n"),
                                  QByteArray("P6\n1 1\n65535\n"), QByteArray(25, 'X')}) {
        QImage output;
        REQUIRE(!media::RgbPreview().push(bad, output) && output.isNull());
    }

    media::Source source{media::Source::Tcp, "rtsp://127.0.0.1/camera"};
    const auto record = source.arguments(true);
    REQUIRE(source.arguments(false).contains("mjpeg"));
    source.directPreview = true;
    REQUIRE(source.arguments(false).contains("ppm") && source.arguments(false).contains("rgb24"));
    REQUIRE(source.arguments(true) == record && record.contains("copy"));
    source.audio = true;
    REQUIRE(source.arguments(false).contains("mjpeg") && source.arguments(false).contains("avi"));
    source.audio = false;
    source.replay = true;
    REQUIRE(source.arguments(false).contains("mjpeg"));
    source.replay = false;
    source.mode = media::Source::Local;
    REQUIRE(source.arguments(false).contains("mjpeg"));
    qInfo() << "PASS split and coalesced RGB frames, resize, invalid headers, recording and audio fallback";
    return 0;
}
