// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include "mkvparser/mkvparser.h"

namespace android::coreless_dts {

// ETSI TS 102 114, extension substream and audio asset descriptor.
// Recognize only a self-contained single XLL asset. Leave all other
// layouts (including a preceding core) on the existing MIME path.
class Bits {
public:
    Bits(const uint8_t* data, size_t end) : mData(data), mEnd(end) {}
    unsigned get(unsigned count) {
        if (!valid || count > 32 || pos > mEnd || count > mEnd - pos) {
            valid = false;
            return 0;
        }
        unsigned value = 0;
        for (unsigned i = 0; i < count; ++i) {
            value = (value << 1) | ((mData[pos / 8] >> (7 - pos % 8)) & 1);
            ++pos;
        }
        return value;
    }
    bool valid = true;
    size_t pos = 0;
private:
    const uint8_t* mData;
    size_t mEnd;
};

inline bool isLossless(const uint8_t* data, size_t header, size_t frame) {
    if (header < 10 || header > 256 || frame < header + 4 ||
        memcmp(data, "\x64\x58\x20\x25", 4) ||
        memcmp(data + header, "\x41\xa2\x95\x47", 4)) return false;

    uint16_t crc = 0xffff;
    for (size_t i = 5; i < header; ++i) {
        crc ^= uint16_t(data[i]) << 8;
        for (int j = 0; j < 8; ++j) {
            crc = ((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0)) & 0xffff;
        }
    }
    if (crc) return false;

    Bits b(data, (header - 2) * 8);
    b.pos = 40;
    // Substream zero, short lengths, static fields present.
    if (b.get(3) || b.get(8) + 1 != header || b.get(16) + 1 != frame ||
        !b.get(1)) return false;
    b.get(5);  // clock and duration
    // No timecode, one presentation and one active asset, no mixing.
    if (b.get(1) || b.get(6) || !b.get(1) || b.get(8) != 1 ||
        b.get(1) || b.get(16) + 1 != frame - header) return false;

    const size_t start = b.pos;
    const size_t end = start + 8 * (b.get(9) + 1);
    if (end >= (header - 2) * 8 || b.get(3)) return false;
    if (b.get(1)) b.get(4);   // asset type
    if (b.get(1)) b.get(24);  // language
    if (b.get(1)) return false;  // optional text
    b.get(9);  // PCM resolution and rate
    const unsigned channels = b.get(8) + 1;
    if (!b.get(1)) return false;  // require one-to-one speaker map
    const bool stereo = channels > 2 && b.get(1);
    if (channels > 6) b.get(1);
    if (b.get(1)) b.get(4 * (b.get(2) + 1));
    if (b.get(3)) return false;  // remapping sets
    const bool drc = b.get(1);
    if (drc) b.get(8);
    if (b.get(1)) b.get(5);
    if (drc && stereo) b.get(8);

    // Lossless-only coding mode, entire asset XLL, sync at offset zero.
    if (b.get(2) != 1 || b.get(16) + 1 != frame - header || !b.get(1)) return false;
    b.get(4);
    b.get(b.get(5) + 1);
    if (b.get(16)) return false;
    b.get(3);  // stream ID
    if (!b.valid || b.pos > end) return false;
    b.pos = end;
    return !b.get(1) && b.valid;  // no backward-compatible core
}

// Shared by all eligible tracks in addTracks(). Resume only when a track
// hasn't been seen yet. Cluster owns the entries for the duration of lookup.
class FirstBlocks {
public:
    const mkvparser::Block* find(const mkvparser::Cluster* cluster, long long track) {
        for (size_t i = 0; i < mCount; ++i) {
            if (mBlocks[i]->GetTrackNumber() == track) return mBlocks[i];
        }
        while (mCount < kLimit && !mDone && cluster && !cluster->EOS()) {
            const mkvparser::BlockEntry* entry = nullptr;
            const auto status = mLast ? cluster->GetNext(mLast, entry) : cluster->GetFirst(entry);
            if (status != 0 || !entry || entry->EOS() || !entry->GetBlock()) {
                mDone = true;
                break;
            }
            mLast = entry;
            const auto* block = entry->GetBlock();
            mBlocks[mCount++] = block;
            if (block->GetTrackNumber() == track) return block;
        }
        return nullptr;
    }

private:
    static constexpr size_t kLimit = 32;
    const mkvparser::Block* mBlocks[kLimit]{};
    const mkvparser::BlockEntry* mLast = nullptr;
    size_t mCount = 0;
    bool mDone = false;
};

template<class Read>
bool probe(const mkvparser::Block* block, Read read) {
    if (!block) return false;
    if (block->GetFrameCount() < 1) return false;
    const auto& f = block->GetFrame(0);
    uint8_t data[256 + 4];
    if (f.len < 14 || f.len > 65536 || f.pos < 0 || f.pos > INT64_MAX - f.len ||
        !read(f.pos, data, 10) || memcmp(data, "\x64\x58\x20\x25", 4) ||
        (data[5] & 0xe0)) return false;
    const size_t h = 1 + ((data[5] & 31) << 3) + (data[6] >> 5);
    return h >= 10 && h + 4 <= static_cast<size_t>(f.len) &&
            read(f.pos + 10, data + 10, h - 6) && isLossless(data, h, f.len);
}

}  // namespace android::coreless_dts
