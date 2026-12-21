#include "ui/TileCache.h"

#include <QImage>
#include <QtTest>

namespace {

QImage solidImage(int width, int height, const QColor &color)
{
    QImage image(width, height, QImage::Format_ARGB32);
    image.fill(color);
    return image;
}

bool sameKey(const offlinepdf::ui::TileKey &a, const offlinepdf::ui::TileKey &b)
{
    return a == b;
}

} // namespace

class TileCacheTest final : public QObject
{
    Q_OBJECT

private slots:
    void comparesAndHashesKeys();
    void boundsBytesAndEvictsLeastRecentlyUsed();
    void replacesAndRemovesEntries();
    void adaptsToLimitChanges();
};

void TileCacheTest::comparesAndHashesKeys()
{
    offlinepdf::ui::TileKey key;
    key.documentGeneration = 3;
    key.pageIndex = 2;
    key.rotation = 1;
    key.pagePixelWidth = 1024;
    key.pagePixelHeight = 768;
    key.x = 512;
    key.y = 256;
    key.width = 512;
    key.height = 512;

    offlinepdf::ui::TileKey same = key;
    QVERIFY(sameKey(key, same));
    QCOMPARE(qHash(key), qHash(same));

    same.pagePixelHeight += 1;
    QVERIFY(!sameKey(key, same));

    offlinepdf::ui::TileCache cache;
    cache.insert(key, solidImage(4, 4, Qt::red));
    cache.insert(same, solidImage(4, 4, Qt::red));
    QCOMPARE(cache.count(), qsizetype(2));
}

void TileCacheTest::boundsBytesAndEvictsLeastRecentlyUsed()
{
    offlinepdf::ui::TileCache cache(1000);
    const QImage first = solidImage(10, 10, Qt::red);
    const QImage second = solidImage(10, 10, Qt::green);
    const QImage third = solidImage(10, 10, Qt::blue);
    const QImage fourth = solidImage(10, 10, Qt::yellow);
    QCOMPARE(first.sizeInBytes(), size_t(400));

    offlinepdf::ui::TileKey keyA;
    keyA.x = 0;
    offlinepdf::ui::TileKey keyB;
    keyB.x = 512;
    offlinepdf::ui::TileKey keyC;
    keyC.x = 1024;
    offlinepdf::ui::TileKey keyD;
    keyD.x = 2048;

    cache.insert(keyA, first);
    cache.insert(keyB, second);
    QCOMPARE(cache.count(), qsizetype(2));
    QCOMPARE(cache.byteSize(), qsizetype(800));
    QVERIFY(cache.byteSize() <= cache.byteLimit());

    const QImage *foundA = cache.find(keyA);
    QVERIFY(foundA != nullptr);
    QCOMPARE(foundA->pixelColor(0, 0), QColor(Qt::red));

    cache.insert(keyC, third);
    QCOMPARE(cache.count(), qsizetype(2));
    QCOMPARE(cache.byteSize(), qsizetype(800));
    QVERIFY(!cache.contains(keyB));
    QVERIFY(cache.contains(keyA));
    QVERIFY(cache.contains(keyC));

    QVERIFY(cache.find(keyA) != nullptr);
    cache.insert(keyD, fourth);
    QVERIFY(cache.contains(keyA));
    QVERIFY(!cache.contains(keyC));
    QVERIFY(cache.contains(keyD));
    QCOMPARE(cache.byteSize(), qsizetype(800));

    cache.setByteLimit(400);
    QCOMPARE(cache.count(), qsizetype(1));
    QCOMPARE(cache.byteSize(), qsizetype(400));
    QVERIFY(cache.contains(keyD));
    QVERIFY(!cache.contains(keyA));

    cache.setByteLimit(200);
    QCOMPARE(cache.count(), qsizetype(0));
    QCOMPARE(cache.byteSize(), qsizetype(0));

    cache.setByteLimit(1000);
    cache.insert(keyD, fourth);
    cache.insert(keyD, second);
    QCOMPARE(cache.count(), qsizetype(1));
    QCOMPARE(cache.byteSize(), qsizetype(400));
    QCOMPARE(cache.find(keyD)->pixelColor(0, 0), QColor(Qt::green));

    cache.insert(keyA, solidImage(20, 20, Qt::red));
    QCOMPARE(cache.count(), qsizetype(1));
    QCOMPARE(cache.byteSize(), qsizetype(400));
    QVERIFY(cache.contains(keyD));
    QVERIFY(!cache.contains(keyA));

    cache.insert(keyD, solidImage(20, 20, Qt::red));
    QVERIFY(!cache.contains(keyD));
    QCOMPARE(cache.count(), qsizetype(0));
    QCOMPARE(cache.byteSize(), qsizetype(0));
}

void TileCacheTest::replacesAndRemovesEntries()
{
    offlinepdf::ui::TileCache cache(1000);
    offlinepdf::ui::TileKey key;
    key.pageIndex = 4;

    cache.insert(key, solidImage(10, 10, Qt::red));
    cache.insert(key, solidImage(5, 5, Qt::green));
    QCOMPARE(cache.count(), qsizetype(1));
    QCOMPARE(cache.byteSize(), qsizetype(100));
    QCOMPARE(cache.find(key)->width(), 5);

    offlinepdf::ui::TileKey other = key;
    other.pageIndex = 5;
    cache.insert(other, solidImage(10, 10, Qt::blue));
    QCOMPARE(cache.byteSize(), qsizetype(500));

    cache.remove(key);
    QVERIFY(!cache.contains(key));
    QVERIFY(cache.contains(other));
    QCOMPARE(cache.byteSize(), qsizetype(400));

    cache.remove(key);
    QCOMPARE(cache.byteSize(), qsizetype(400));

    cache.insert(offlinepdf::ui::TileKey{}, QImage());
    QCOMPARE(cache.count(), qsizetype(1));

    cache.clear();
    QCOMPARE(cache.count(), qsizetype(0));
    QCOMPARE(cache.byteSize(), qsizetype(0));
    QVERIFY(cache.find(other) == nullptr);
}

void TileCacheTest::adaptsToLimitChanges()
{
    offlinepdf::ui::TileCache cache(0);
    offlinepdf::ui::TileKey key;
    key.pageIndex = 1;

    cache.insert(key, solidImage(4, 4, Qt::red));
    QCOMPARE(cache.count(), qsizetype(0));
    QCOMPARE(cache.byteSize(), qsizetype(0));

    cache.setByteLimit(500);
    QCOMPARE(cache.byteLimit(), qsizetype(500));
    cache.insert(key, solidImage(8, 8, Qt::blue));
    QCOMPARE(cache.byteSize(), qsizetype(256));

    cache.setByteLimit(-10);
    QCOMPARE(cache.byteLimit(), qsizetype(0));
    QCOMPARE(cache.count(), qsizetype(0));
}

QTEST_GUILESS_MAIN(TileCacheTest)

#include "TileCacheTest.moc"
