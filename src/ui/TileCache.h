#pragma once

#include <QHash>
#include <QImage>
#include <QList>

#include <cstddef>

namespace offlinepdf::ui {

struct TileKey {
    quint64 documentGeneration = 0;
    int pageIndex = 0;
    int rotation = 0;
    int pagePixelWidth = 0;
    int pagePixelHeight = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    bool operator==(const TileKey &other) const;
};

size_t qHash(const TileKey &key, size_t seed = 0) noexcept;

class TileCache final
{
public:
    static constexpr qsizetype kDefaultByteLimit = 64 * 1024 * 1024;

    explicit TileCache(qsizetype byteLimit = kDefaultByteLimit);

    void setByteLimit(qsizetype byteLimit);
    qsizetype byteLimit() const;
    qsizetype byteSize() const;
    qsizetype count() const;

    bool contains(const TileKey &key) const;
    const QImage *find(const TileKey &key);
    void insert(const TileKey &key, const QImage &image);
    void remove(const TileKey &key);
    void clear();

private:
    struct Entry {
        QImage image;
        qsizetype bytes = 0;
    };

    void touch(const TileKey &key);
    void evictToFit(qsizetype neededBytes);

    QHash<TileKey, Entry> entries_;
    QList<TileKey> order_;
    qsizetype byteLimit_ = kDefaultByteLimit;
    qsizetype byteSize_ = 0;
};

} // namespace offlinepdf::ui
