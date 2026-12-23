// SPDX-License-Identifier: Apache-2.0
#include "CorelessDts.h"
#include "mkvparser/mkvreader.h"
#include <cassert>
#include <cstdio>
#include <memory>
#include <string>
#include <array>
#include <random>

static void testReader() {
    using android::coreless_dts::Bits;
    const uint8_t data[] = {0xa5, 0x5a, 0xff, 0x01};
    Bits bits(data, 32);
    assert(bits.get(0) == 0 && bits.valid && bits.pos == 0);
    assert(bits.get(3) == 5 && bits.get(5) == 5);
    assert(bits.get(24) == 0x5aff01 && bits.pos == 32);
    assert(bits.get(0) == 0 && bits.valid && bits.pos == 32);
    assert(bits.get(1) == 0 && !bits.valid && bits.pos == 32);
    Bits full(data, 32);
    assert(full.get(32) == 0xa55aff01u && full.valid && full.pos == 32);
    Bits invalid(data, 32);
    assert(invalid.get(33) == 0 && !invalid.valid && invalid.pos == 0);
    assert(invalid.get(1) == 0 && !invalid.valid && invalid.pos == 0);
    Bits past(data, 7);
    past.pos = 8;
    assert(past.get(1) == 0 && !past.valid && past.pos == 8);
}

int main(int argc, char** argv) {
    testReader();
    if (argc == 1) return 0;
    for (int i = 1; i < argc; ++i) {
        mkvparser::MkvReader reader;
        assert(!reader.Open(argv[i]));
        mkvparser::EBMLHeader ebml;
        long long pos = 0;
        assert(!ebml.Parse(&reader, pos));
        mkvparser::Segment* raw = nullptr;
        assert(!mkvparser::Segment::CreateInstance(&reader, pos, raw));
        std::unique_ptr<mkvparser::Segment> segment(raw);
        assert(!segment->ParseHeaders());
        long len;
        assert(segment->LoadCluster(pos, len) >= 0);
        auto track = segment->GetTracks()->GetTrackByIndex(0);
        std::string path(argv[i]);
        const bool expected = path.find("_none.mkv") != std::string::npos ||
                path.find("control-") != std::string::npos;
        auto test = [&](int budget, int fail, int flip) {
            int calls = 0;
            return android::coreless_dts::probe(segment->GetFirst(), track->GetNumber(), budget,
                    [&](int64_t offset, uint8_t* data, size_t n) {
                        assert(n <= 260 && ++calls <= 2);
                        if (calls == fail || reader.Read(offset, n, data)) return false;
                        if (calls == 2 && flip >= 0 && size_t(flip) < n) data[flip] ^= 1;
                        return true;
                    });
        };
        bool result = test(32, 0, -1);
        printf("%s XLL=%d\n", argv[i], result);
        fflush(stdout);
        assert(result == expected);
        assert(!test(0, 0, -1));
        assert(!test(32, 1, -1));
        assert(!test(32, 2, -1));
        if (expected) {
            const mkvparser::BlockEntry* entry = nullptr;
            assert(segment->GetFirst()->GetFirst(entry) == 0 && entry);
            const auto& frame = entry->GetBlock()->GetFrame(0);
            std::array<uint8_t, 32> sample{};
            assert(frame.len == 68 && !reader.Read(frame.pos, sample.size(), sample.data()));
            using android::coreless_dts::isLossless;
            assert(isLossless(sample.data(), 28, frame.len));
            for (size_t n = 0; n < 68; ++n) assert(!isLossless(sample.data(), 28, n));
            // Recompute CRC to exercise descriptor bounds and mode checks independently.
            auto seal = [](auto& bytes) {
                unsigned crc = 65535;
                for (int i = 5; i < 26; ++i) {
                    crc ^= unsigned(bytes[i]) << 8;
                    for (int bit = 0; bit < 8; ++bit)
                        crc = ((crc << 1) ^ (crc & 32768 ? 0x1021 : 0)) & 65535;
                }
                bytes[26] = crc >> 8;
                bytes[27] = crc & 255;
            };
            auto copy = sample;
            seal(copy);
            assert(copy == sample);
            for (int bit : {42, 67, 152, 153, 202}) {
                copy = sample;
                copy[bit / 8] ^= 128 >> (bit % 8);
                seal(copy);
                assert(!isLossless(copy.data(), 28, frame.len));
            }
            std::mt19937 rng(123);
            for (int i = 0; i < 10000; ++i) {
                copy = sample;
                copy[8 + rng() % 18] ^= rng() & 255;
                seal(copy);
                volatile bool result = isLossless(copy.data(), 28, frame.len);
                (void)result;
            }
            for (int k = 0; k < 22; ++k) assert(!test(32, 0, k));
        }
    }
}
