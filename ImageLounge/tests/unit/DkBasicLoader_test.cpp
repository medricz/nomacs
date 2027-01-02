#include "DkBasicLoader.h"
#include "DkSettings.h"

#include <QColorSpace>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <algorithm>

using nmc::DkBasicLoader;
using nmc::DkSettingsManager;

namespace
{
QImage gradient16Bpp()
{
    QImage image(64, 64, QImage::Format_RGBX64);
    for (int y = 0; y < image.height(); y++) {
        for (int x = 0; x < image.width(); x++) {
            image.setPixelColor(x, y, QColor::fromRgba64(x * 1000, y * 1000, x * y * 16));
        }
    }
    return image;
}

QImage saveAndLoad(const QTemporaryDir &dir, const QString &fileName, const QImage &image, int compression = -1)
{
    const QString filePath = dir.filePath(fileName);
    EXPECT_TRUE(DkBasicLoader::save(filePath, image, {}, compression));
    return QImage(filePath);
}

QImage toSRgb(QImage image)
{
    if (!image.colorSpace().isValid()) {
        image.setColorSpace(QColorSpace::SRgb); // same as DkBasicLoader when loading
    }
    return image.convertedToColorSpace(QColorSpace::SRgb).convertToFormat(QImage::Format_RGB32);
}

int maxDifference(const QImage &a, const QImage &b)
{
    int diff = 0;
    for (int y = 0; y < a.height(); y++) {
        for (int x = 0; x < a.width(); x++) {
            const QRgb p = a.pixel(x, y);
            const QRgb q = b.pixel(x, y);
            diff = std::max({diff, qAbs(qRed(p) - qRed(q)), qAbs(qGreen(p) - qGreen(q)), qAbs(qBlue(p) - qBlue(q))});
        }
    }
    return diff;
}
}

TEST(DkBasicLoader, SavedIconCanBeOpened)
{
    if (!QImageReader::supportedImageFormats().contains("ico"))
        GTEST_SKIP() << "ico plugin is missing";

    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    for (const auto format : {QImage::Format_RGB32, QImage::Format_ARGB32}) {
        for (const QSize size : {QSize(16, 16), QSize(100, 60), QSize(256, 256), QSize(1024, 512)}) {
            SCOPED_TRACE(testing::Message() << size.width() << "x" << size.height() << " format " << format);
            const QString path = dir.filePath(QString("%1x%2-%3.ico").arg(size.width()).arg(size.height()).arg(format));
            ASSERT_FALSE(QFileInfo::exists(path));

            QImage image(size, format);
            image.fill(Qt::red);
            if (image.hasAlphaChannel()) {
                // clear a corner that is large enough to survive the scaling
                for (int y = 0; y < size.height() / 4; ++y)
                    for (int x = 0; x < size.width() / 4; ++x)
                        image.setPixelColor(x, y, Qt::transparent);
            }
            ASSERT_TRUE(DkBasicLoader::save(path, image, {}, -1));

            QImageReader reader(path);
            const QImage icon = reader.read();
            ASSERT_FALSE(icon.isNull()) << reader.errorString().toStdString();
            // icons are limited to 256x256
            EXPECT_EQ(icon.size(), size.boundedTo(size.scaled(256, 256, Qt::KeepAspectRatio)));
            EXPECT_EQ(icon.pixelColor(icon.width() / 2, icon.height() / 2), QColor(Qt::red));
            EXPECT_EQ(icon.pixelColor(0, 0).alpha(), image.pixelColor(0, 0).alpha());
        }
    }
}

TEST(DkBasicLoader, SaveJpegUsesDefaultQualitySetting)
{
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    const int quality = 84; // not the default of nomacs or Qt
    const QImage image = gradient16Bpp();
    const QImage expected = saveAndLoad(dir, "expected.jpg", image, quality);
    ASSERT_FALSE(expected.isNull());

    int &setting = DkSettingsManager::param().app().defaultJpgQuality;
    const int oldSetting = setting;
    setting = quality;
    for (const char *fileName : {"a.jpg", "b.JPG", "c.jpeg", "d.JPEG"}) {
        EXPECT_EQ(saveAndLoad(dir, fileName, image), expected) << fileName;
    }
    setting = oldSetting;
}

TEST(DkBasicLoader, SavePngPreserves16Bpp)
{
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    const QImage image = gradient16Bpp();
    EXPECT_EQ(saveAndLoad(dir, "a.png", image), image);
    EXPECT_EQ(saveAndLoad(dir, "b.PNG", image), image);
}

TEST(DkBasicLoader, SaveJpeg2000PreservesGrayscaleLook)
{
    if (!QImageWriter::supportedImageFormats().contains("jp2")) {
        GTEST_SKIP() << "no JPEG 2000 plugin";
    }

    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    QImage gray(256, 16, QImage::Format_Grayscale16);
    for (int y = 0; y < gray.height(); y++) {
        auto *row = reinterpret_cast<quint16 *>(gray.scanLine(y));
        for (int x = 0; x < gray.width(); x++) {
            row[x] = static_cast<quint16>(std::min(x * 257 + y, 65535)); // y only shows with 16 bits
        }
    }

    const auto check = [&](QImage::Format format, const QColorSpace &colorSpace) {
        SCOPED_TRACE("format " + std::to_string(format) + ", " + colorSpace.description().toStdString());
        QImage image = gray.convertToFormat(format);
        image.setColorSpace(colorSpace);

        const QString filePath = dir.filePath("gray.jp2");
        ASSERT_TRUE(DkBasicLoader::save(filePath, image, {}, -1));

        QImage saved(filePath);
        ASSERT_FALSE(saved.isNull());
        ASSERT_EQ(saved.size(), image.size());
        // Qt's plugin on macOS compresses with loss
        EXPECT_LE(maxDifference(toSRgb(image), toSRgb(saved)), 2);
        if (saved.format() == QImage::Format_Grayscale16) {
            saved.setColorSpace(colorSpace); // only compare the pixels
            EXPECT_EQ(saved, image);
        }
    };

    check(QImage::Format_Indexed8, QColorSpace::SRgb);
    check(QImage::Format_Grayscale8, QColorSpace::SRgb);
    check(QImage::Format_Grayscale8, QColorSpace::AdobeRgb);
    check(QImage::Format_Grayscale16, QColorSpace::SRgb);

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    const QColorSpace gamma28{QPointF{0.3127, 0.3290}, QColorSpace::TransferFunction::Gamma, 2.8f};
    check(QImage::Format_Grayscale8, gamma28);
    check(QImage::Format_Grayscale16, gamma28);
#endif
}

TEST(DkBasicLoader, SaveGrayscaleAsRgbPreservesLook)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
    GTEST_SKIP() << "Qt has no grayscale profiles";
#else
    const QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());

    QImage image(64, 64, QImage::Format_Grayscale16);
    image.fill(Qt::gray);
    image.setColorSpace(QColorSpace{QPointF{0.3127, 0.3290}, QColorSpace::TransferFunction::Gamma, 2.8f});
    const int gray = qGray(toSRgb(image).pixel(32, 32));

    // Qt turns this one into RGB, but keeps the grayscale profile
    const QImage rotated = image.transformed(QTransform().rotate(45));

    for (const QImage &img : {image, rotated}) {
        SCOPED_TRACE(img.format());
        const QImage saved = saveAndLoad(dir, "gray.jpg", img, 100);
        ASSERT_FALSE(saved.isNull());
        EXPECT_EQ(saved.colorSpace().colorModel(), QColorSpace::ColorModel::Rgb);
        EXPECT_NEAR(qGray(toSRgb(saved).pixel(saved.rect().center())), gray, 1);
    }
#endif
}
