#include "trinity.h"

#include <algorithm>
#include <cstdint>

#include "../fb/flatbuf.h"

namespace ls {

static constexpr uint64_t kCacheBytes = 1ull << 30;  // packs kept in memory

bool TrinityFs::open(const std::string &romfs, std::string &err) {
    Bytes fd;
    if (!read_file(romfs + "/arc/data.trpfd", fd)) { err = "no arc/data.trpfd under " + romfs; return false; }
    trpfs_ = romfs + "/arc/data.trpfs";
    romfs_ = romfs;
    fb::Table root = fb::Table::root(fb::Buf{fd.data(), fd.size()});
    fb::Vec hashes = root.vec(0), names = root.vec(1), infos = root.vec(2);
    if (!root.ok || !hashes || !names || !infos || infos.count != hashes.count) { err = "data.trpfd: unexpected layout"; return false; }
    pack_names_.reserve(names.count);
    for (uint32_t i = 0; i < names.count; i++) pack_names_.emplace_back(names.string(i));
    files_.resize(hashes.count);
    for (uint32_t i = 0; i < hashes.count; i++) {
        files_[i].hash = hashes.scalar<uint64_t>(i);
        files_[i].pack = (uint32_t)infos.table(i).scalar<uint64_t>(0);
        index_[files_[i].hash] = i;
    }
    // data.trpfs: "ONEPACK\0", the offset of its table {pack name hashes, pack offsets}
    Bytes head;
    if (!read_file(trpfs_, head, 0, 16) || std::memcmp(head.data(), "ONEPACK", 8)) { err = "data.trpfs: not a ONEPACK"; return false; }
    uint64_t toff = rd<uint64_t>(head.data(), head.size(), 8), total = file_size(trpfs_);
    Bytes tab;
    if (toff >= total || !read_file(trpfs_, tab, toff, total - toff)) { err = "data.trpfs: bad table offset"; return false; }
    fb::Table t = fb::Table::root(fb::Buf{tab.data(), tab.size()});
    fb::Vec ph = t.vec(0), po = t.vec(1);
    if (!ph || !po || ph.count != po.count) { err = "data.trpfs: unexpected table"; return false; }
    std::unordered_map<uint64_t, uint64_t> off;
    std::vector<uint64_t> starts;
    for (uint32_t i = 0; i < ph.count; i++) off[ph.scalar<uint64_t>(i)] = po.scalar<uint64_t>(i), starts.push_back(po.scalar<uint64_t>(i));
    starts.push_back(toff);
    std::sort(starts.begin(), starts.end());
    packs_.resize(pack_names_.size());
    for (size_t i = 0; i < pack_names_.size(); i++) {
        auto it = off.find(fnv1a64(pack_names_[i]));
        if (it == off.end()) continue;  // (size 0: missing)
        auto nx = std::upper_bound(starts.begin(), starts.end(), it->second);
        packs_[i].offset = it->second;
        packs_[i].size = nx != starts.end() ? *nx - it->second : 0;
    }
    return true;
}

bool TrinityFs::load_pack(uint32_t i, std::string &err) {
    if (i >= packs_.size() || !packs_[i].size) { err = "pack missing from data.trpfs"; return false; }
    Pack &p = packs_[i];
    p.used = ++clock_;
    if (!p.data.empty()) return true;
    if (!read_file(trpfs_, p.data, p.offset, p.size)) { err = "data.trpfs: read failed"; return false; }
    cached_bytes_ += p.data.size();
    while (cached_bytes_ > kCacheBytes) {  // (least recently used out)
        Pack *old = nullptr;
        for (Pack &q : packs_) if (!q.data.empty() && &q != &p && (!old || q.used < old->used)) old = &q;
        if (!old) break;
        cached_bytes_ -= old->data.size();
        Bytes().swap(old->data);
    }
    return true;
}

// TRPAK: {hashes: [u64] sorted, files: [{unk: u32, compression: i8, level: u8, size: u64, data: [u8]}]}
bool TrinityFs::entry(uint32_t pack, uint64_t hash, const uint8_t *&data, size_t &n, uint64_t &size, Codec &codec, std::string &err) {
    if (!load_pack(pack, err)) return false;
    const Bytes &pk = packs_[pack].data;
    fb::Table t = fb::Table::root(fb::Buf{pk.data(), pk.size()});
    fb::Vec hs = t.vec(0), fs = t.vec(1);
    if (!hs || !fs || hs.count != fs.count) { err = "TRPAK: unexpected layout"; return false; }
    uint32_t lo = 0, hi = hs.count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (hs.scalar<uint64_t>(mid) < hash) lo = mid + 1;
        else hi = mid;
    }
    if (lo == hs.count || hs.scalar<uint64_t>(lo) != hash) { err = "file not in its pack"; return false; }
    fb::Table e = fs.table(lo);
    fb::Vec d = e.vec(4);
    if (!e.ok || !d || !d.bytes_ok()) { err = "TRPAK: bad entry"; return false; }
    codec = codec_trinity(e.scalar<int8_t>(1, -1));
    size = e.scalar<uint64_t>(3, d.count);
    if (codec == Codec::None) size = d.count;
    data = d.bytes(), n = d.count;
    return true;
}

bool TrinityFs::stat(uint64_t hash, uint64_t &size, Codec &codec, std::string &err) {
    std::lock_guard<std::mutex> g(lock_);
    auto it = index_.find(hash);
    if (it == index_.end()) { err = "no such file"; return false; }
    const uint8_t *d;
    size_t n;
    return entry(files_[it->second].pack, hash, d, n, size, codec, err);
}

bool TrinityFs::read(uint64_t hash, Bytes &out, std::string &err, Codec *codec_out) {
    std::lock_guard<std::mutex> g(lock_);
    auto it = index_.find(hash);
    if (it == index_.end()) { err = "no such file"; return false; }
    const uint8_t *d;
    size_t n;
    uint64_t size;
    Codec c;
    if (!entry(files_[it->second].pack, hash, d, n, size, c, err)) return false;
    if (codec_out) *codec_out = c;
    if (size > (2ull << 30)) { err = "implausible size"; return false; }
    out.resize(size);
    return decompress(c, d, n, out.data(), size, err);
}

bool TrinityFs::read_pack_hashes(std::string &err) {
    if (!pack_hashes_.empty()) return true;
    std::vector<PackHashes> all(packs_.size());
    for (size_t pi = 0; pi < packs_.size(); pi++) {
        const Pack &pk = packs_[pi];
        if (!pk.size) continue;
        Bytes head;
        if (!read_file(trpfs_, head, pk.offset, std::min<uint64_t>(pk.size, 256))) { err = "data.trpfs: read failed"; return false; }
        uint32_t root = rd<uint32_t>(head.data(), head.size(), 0);
        if (root + 4 > head.size()) {  // (a root further in: read more)
            if (!read_file(trpfs_, head, pk.offset, std::min<uint64_t>(pk.size, 1 << 16))) { err = "data.trpfs: read failed"; return false; }
        }
        int32_t vt = (int32_t)root - rd<int32_t>(head.data(), head.size(), root);
        uint16_t f0 = vt >= 0 ? rd<uint16_t>(head.data(), head.size(), (size_t)vt + 4) : 0;
        if (!f0) continue;
        uint64_t slot = root + f0, vec = slot + rd<uint32_t>(head.data(), head.size(), slot);
        Bytes hv;
        if (!read_file(trpfs_, hv, pk.offset + vec, 4)) continue;
        uint32_t n = rd<uint32_t>(hv.data(), 4, 0);
        if (vec + 4 + 8ull * n > pk.size || !read_file(trpfs_, hv, pk.offset + vec + 4, 8ull * n)) continue;
        all[pi].at = pk.offset + vec + 4;
        all[pi].hashes.resize(n);
        std::memcpy(all[pi].hashes.data(), hv.data(), 8ull * n);
    }
    pack_hashes_ = std::move(all);
    return true;
}

std::vector<uint32_t> TrinityFs::packs_with(uint64_t hash, std::string &err) {
    std::lock_guard<std::mutex> g(lock_);
    std::vector<uint32_t> out;
    auto it = index_.find(hash);
    if (it != index_.end()) out.push_back(files_[it->second].pack);
    if (!read_pack_hashes(err)) return out;
    for (uint32_t i = 0; i < pack_hashes_.size(); i++)
        if (std::binary_search(pack_hashes_[i].hashes.begin(), pack_hashes_[i].hashes.end(), hash) && (out.empty() || out[0] != i)) out.push_back(i);
    return out;
}

bool TrinityFs::pack_renames(const std::unordered_set<uint64_t> &files, std::vector<std::pair<uint64_t, uint64_t>> &out, std::string &err) {
    std::lock_guard<std::mutex> g(lock_);
    if (!read_pack_hashes(err)) return false;
    for (uint64_t h : files) {
        if (!index_.count(h)) continue;
        for (const PackHashes &ph : pack_hashes_) {  // (every pack holding a copy)
            const std::vector<uint64_t> &hs = ph.hashes;
            auto it = std::lower_bound(hs.begin(), hs.end(), h);
            if (it == hs.end() || *it != h) continue;
            size_t lo = (size_t)(it - hs.begin());
            uint64_t prev = lo ? hs[lo - 1] : 0, next = lo + 1 < hs.size() ? hs[lo + 1] : ~0ull, v = 0;
            for (uint64_t c : {h + 1, h - 1, h + 2, h - 2, prev + (next - prev) / 2})
                if (c > prev && c < next && c != h && !index_.count(c)) { v = c; break; }
            if (!v) { err = "no free hash beside " + hex64(h); return false; }
            out.push_back({ph.at + 8ull * lo, v});
        }
    }
    return true;
}

}  // namespace ls

namespace ls {

bool TrinityFs::trpfd_without(const std::unordered_set<uint64_t> &remove, Bytes &out, std::string &err) const {
    if (!read_file(romfs_ + "/arc/data.trpfd", out)) { err = "can't read the game's data.trpfd"; return false; }
    fb::Buf b{out.data(), out.size()};
    fb::Table root = fb::Table::root(b);
    fb::Vec hashes = root.vec(0), infos = root.vec(2);
    if (!root.ok || !hashes || !infos || hashes.count != infos.count || (uint64_t)hashes.pos + 8ull * hashes.count > out.size() ||
        (uint64_t)infos.pos + 4ull * infos.count > out.size()) {
        err = "data.trpfd: unexpected layout";
        return false;
    }
    uint8_t *p = out.data();
    uint32_t k = 0;
    for (uint32_t i = 0; i < hashes.count; i++) {
        uint64_t h;
        std::memcpy(&h, p + hashes.pos + 8ull * i, 8);
        if (remove.count(h)) continue;
        if (k != i) {
            std::memcpy(p + hashes.pos + 8ull * k, &h, 8);
            uint32_t rel;  // (a vector of tables holds offsets from each slot: moved down, they grow by the distance)
            std::memcpy(&rel, p + infos.pos + 4ull * i, 4);
            rel += 4 * (i - k);
            std::memcpy(p + infos.pos + 4ull * k, &rel, 4);
        }
        k++;
    }
    std::memcpy(p + hashes.pos - 4, &k, 4);  // the counts
    std::memcpy(p + infos.pos - 4, &k, 4);
    return true;
}

}  // namespace ls
