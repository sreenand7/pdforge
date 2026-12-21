#include "ui/TileCache.h"

#include <algorithm>

namespace offlinepdf::ui {

bool TileKey::operator==(const TileKey &other) const
{
    return documentGeneration == other.documentGeneration && pageIndex == other.pageIndex
        && rotation == other.rotation && pagePixelWidth == other.pagePixelWidth
        && pagePixelHeight == other.pagePixelHeight && x == other.x && y == other.y
        && width == other.width && height == other.height;
}

size_t qHash(const TileKey &key, size_t seed) noexcept
{
    seed = ::qHash(key.documentGeneration, seed);
    seed = ::qHash(key.pageIndex, seed);
    seed = ::qHash(key.rotation, seed);
    seed = ::qHash(key.pagePixelWidth, seed);
    seed = ::qHash(key.pagePixelHeight, seed);
    seed = ::qHash(key.x, seed);
    seed = ::qHash(key.y, seed);
    seed = ::qHash(key.width, seed);
    return ::qHash(key.height, seed);
}

TileCache::TileCache(qsizetype byteLimit)
    : byteLimit_(std::max<qsizetype>(0, byteLimit))
{
}

void TileCache::setByteLimit(qsizetype byteLimit)
{
    byteLimit_ = std::max<qsizetype>(0, byteLimit);
    evictToFit(0);
}

qsizetype TileCache::byteLimit() const
{
    return byteLimit_;
}

qsizetype TileCache::byteSize() const
{
    return byteSize_;
}

qsizetype TileCache::count() const
{
    return entries_.size();
}

bool TileCache::contains(const TileKey &key) const
{
    return entries_.contains(key);
}

const QImage *TileCache::find(const TileKey &key)
{
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return nullptr;
    }

    touch(key);
    return &it->image;
}

void TileCache::insert(const TileKey &key, const QImage &image)
{
    if (image.isNull()) {
        return;
    }

    const qsizetype bytes = static_cast<qsizetype>(image.sizeInBytes());
    if (bytes <= 0 || bytes > byteLimit_) {
        remove(key);
        return;
    }

    remove(key);
    evictToFit(bytes);
    entries_.insert(key, Entry{image, bytes});
    order_.append(key);
    byteSize_ += bytes;
}

void TileCache::remove(const TileKey &key)
{
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return;
    }

    byteSize_ -= it->bytes;
    entries_.erase(it);
    order_.removeAll(key);
}

void TileCache::clear()
{
    entries_.clear();
    order_.clear();
    byteSize_ = 0;
}

void TileCache::touch(const TileKey &key)
{
    if (order_.isEmpty() || order_.constLast() == key) {
        return;
    }

    const qsizetype removed = order_.removeAll(key);
    if (removed > 0) {
        order_.append(key);
    }
}

void TileCache::evictToFit(qsizetype neededBytes)
{
    while (!order_.isEmpty() && byteSize_ + neededBytes > byteLimit_) {
        const TileKey oldest = order_.takeFirst();
        auto it = entries_.find(oldest);
        if (it != entries_.end()) {
            byteSize_ -= it->bytes;
            entries_.erase(it);
        }
    }
}

} // namespace offlinepdf::ui
