#include "Clipboard.h"

#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QTemporaryDir>
#include <QTest>

// Pasting raw pixels from the clipboard (e.g. Copy image in a browser, without
// file URIs) creates a unique PNG in the destination folder.
class TestClipboardImage : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void imagePasteCreatesPngFile();
    void emptyStemFallsBackToEnglish();
};

void TestClipboardImage::imagePasteCreatesPngFile()
{
    Clipboard clipboard;
    QVERIFY(QGuiApplication::clipboard());
    QGuiApplication::clipboard()->clear();
    QVERIFY(!clipboard.hasFiles());
    QVERIFY(!clipboard.hasImage());

    QImage image(4, 4, QImage::Format_ARGB32);
    image.fill(Qt::red);
    auto *mime = new QMimeData;
    mime->setImageData(image);
    QGuiApplication::clipboard()->setMimeData(mime);

    QVERIFY(clipboard.hasImage());
    QVERIFY(!clipboard.hasFiles());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString first = clipboard.savePastedImage(dir.path(), QStringLiteral("picture"));
    QVERIFY(!first.isEmpty());
    QVERIFY(first.endsWith(QStringLiteral("picture.png")));
    QVERIFY(QFileInfo::exists(first));
    QVERIFY(!QImage(first).isNull());

    // A second paste does not overwrite: creates "picture (1).png".
    const QString second = clipboard.savePastedImage(dir.path(), QStringLiteral("picture"));
    QVERIFY(!second.isEmpty());
    QVERIFY(second.endsWith(QStringLiteral("picture (1).png")));
    QVERIFY(QFileInfo::exists(second));
}

void TestClipboardImage::emptyStemFallsBackToEnglish()
{
    Clipboard clipboard;
    QImage image(4, 4, QImage::Format_ARGB32);
    image.fill(Qt::red);
    auto *mime = new QMimeData;
    mime->setImageData(image);
    QGuiApplication::clipboard()->setMimeData(mime);
    QVERIFY(clipboard.hasImage());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString saved = clipboard.savePastedImage(dir.path(), QStringLiteral(" / "));
    QVERIFY(!saved.isEmpty());
    QVERIFY(saved.endsWith(QStringLiteral("image.png")));
    QVERIFY(QFileInfo::exists(saved));
}

QTEST_MAIN(TestClipboardImage)
#include "tst_clipboardimage.moc"
