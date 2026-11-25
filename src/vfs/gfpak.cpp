#include "gfpak.h"

#include "lz4.h"

#include <algorithm>

namespace ls {

// Header 0x18: magic "GFLXPACK", u32 version, u32 relocated, i32 files, i32 folders; then i64 file table offset, i64 path
// hashes offset, i64 folder offsets[folders]. Path hashes: u64[files]. A folder: {u64 hash, i32 count, u32 pad} then
// count x {u64 name hash, i32 index, u32 pad}. File table: files x {u16 level, u16 compression, i32 size, i32 packed
// size, i32 pad, i64 offset}.
bool Gfpak::open(const std::string &path, std::string &err) {
    // the tables sit before the data: read a first chunk, then up to the furthest table found in it
    Bytes d;
    uint64_t total = file_size(path);
    if (total == ~0ull || !read_file(path, d, 0, std::min<uint64_t>(total, 1 << 20))) { err = "can't read " + path; return false; }
    const uint8_t *p = d.data();
    size_t n = d.size();
    if (n < 0x28 || std::memcmp(p, "GFLXPACK", 8)) { err = "not a GFPAK"; return false; }
    {
        int32_t nf = rd<int32_t>(p, n, 0x10), nd = rd<int32_t>(p, n, 0x14);
        uint64_t need = std::max<uint64_t>(rd<uint64_t>(p, n, 0x18) + (uint64_t)std::max(nf, 0) * 0x18,
                                           rd<uint64_t>(p, n, 0x20) + (uint64_t)std::max(nf, 0) * 8);
        need = std::max<uint64_t>(need, 0x28 + (uint64_t)std::max(nd, 0) * 8);
        for (int f = 0; f < nd && f < 100000; f++) {
            uint64_t fo = rd<uint64_t>(p, n, 0x28 + (size_t)f * 8);
            need = std::max<uint64_t>(need, fo + 0x10 + (uint64_t)std::max(rd<int32_t>(p, n, fo + 8), 0) * 0x10);
        }
        if (need > n && need <= total && need < (256ull << 20)) {
            if (!read_file(path, d, 0, need)) { err = "can't read " + path; return false; }
            p = d.data(), n = d.size();
        }
    }
    int32_t files = rd<int32_t>(p, n, 0x10), folders = rd<int32_t>(p, n, 0x14);
    uint64_t ftab = rd<uint64_t>(p, n, 0x18), hashes = rd<uint64_t>(p, n, 0x20);
    if (files < 0 || folders < 0 || files > 1000000 || ftab + (uint64_t)files * 0x18 > n || hashes + (uint64_t)files * 8 > n) {
        err = "GFPAK: bad header";
        return false;
    }
    entries_.assign((size_t)files, GfpakEntry{});
    for (int i = 0; i < files; i++) {
        GfpakEntry &e = entries_[i];
        size_t o = ftab + (size_t)i * 0x18;
        e.path_hash = rd<uint64_t>(p, n, hashes + (size_t)i * 8);
        e.codec = codec_gfpak(rd<uint16_t>(p, n, o + 2));
        e.size = rd<uint32_t>(p, n, o + 4);
        e.packed = rd<uint32_t>(p, n, o + 8);
        e.offset = rd<uint64_t>(p, n, o + 0x10);
    }
    for (int f = 0; f < folders; f++) {
        uint64_t fo = rd<uint64_t>(p, n, 0x28 + (size_t)f * 8);
        uint64_t fh = rd<uint64_t>(p, n, fo);
        int32_t cnt = rd<int32_t>(p, n, fo + 8);
        for (int k = 0; k < cnt && k < files; k++) {
            size_t eo = fo + 0x10 + (size_t)k * 0x10;
            int32_t idx = rd<int32_t>(p, n, eo + 8);
            if (idx >= 0 && idx < files) entries_[idx].name_hash = rd<uint64_t>(p, n, eo), entries_[idx].folder_hash = fh;
        }
    }
    for (GfpakEntry &e : entries_)
        if (e.offset > total || e.packed > total - e.offset) e.packed = 0, e.size = 0;  // (outside the file: unreadable)
    path_ = path;
    return true;
}

bool Gfpak::read(size_t i, Bytes &out, std::string &err) const {
    if (path_.empty() || i >= entries_.size()) { err = "no such entry"; return false; }
    const GfpakEntry &e = entries_[i];
    Bytes in;
    if (!read_file(path_, in, e.offset, e.packed)) { err = "GFPAK: read failed"; return false; }
    out.resize(e.size);
    return decompress(e.codec, in.data(), in.size(), out.data(), e.size, err);
}

bool Gfpak::replace_entry(Bytes &pack, size_t i, const Bytes &data, std::string &err) {
    const uint8_t *p = pack.data();
    size_t n = pack.size();
    if (n < 0x28 || std::memcmp(p, "GFLXPACK", 8)) { err = "not a GFPAK"; return false; }
    int32_t files = rd<int32_t>(p, n, 0x10);
    uint64_t ftab = rd<uint64_t>(p, n, 0x18);
    if (i >= (size_t)files || ftab + (i + 1) * 0x18 > n) { err = "GFPAK: no such entry"; return false; }
    Bytes comp((size_t)LZ4_compressBound((int)data.size()));
    int cn = LZ4_compress_default((const char *)data.data(), (char *)comp.data(), (int)data.size(), (int)comp.size());
    if (cn <= 0) { err = "LZ4 compression failed"; return false; }
    uint64_t at = (pack.size() + 0xF) & ~0xFull;  // (payloads are 16-aligned)
    pack.resize(at + (size_t)cn, 0);
    std::memcpy(pack.data() + at, comp.data(), (size_t)cn);
    uint8_t *e = pack.data() + ftab + i * 0x18;  // {u16 level, u16 compression, i32 size, i32 packed, i32 pad, i64 offset}
    uint16_t ctype = 2;  // LZ4
    int32_t size = (int32_t)data.size(), packed = cn;
    std::memcpy(e + 2, &ctype, 2);
    std::memcpy(e + 4, &size, 4);
    std::memcpy(e + 8, &packed, 4);
    std::memcpy(e + 0x10, &at, 8);
    return true;
}

bool Gfpak::add_entries(Bytes &pack, uint64_t sibling, const std::vector<NewEntry> &add, std::string &err) {
    const uint8_t *p = pack.data();
    size_t n = pack.size();
    if (n < 0x28 || std::memcmp(p, "GFLXPACK", 8)) { err = "not a GFPAK"; return false; }
    int32_t nf = rd<int32_t>(p, n, 0x10), nd = rd<int32_t>(p, n, 0x14);
    uint64_t ftab = rd<uint64_t>(p, n, 0x18), hashes = rd<uint64_t>(p, n, 0x20);
    if (nf < 0 || nd <= 0 || ftab + (uint64_t)nf * 0x18 > n || hashes + (uint64_t)nf * 8 > n) { err = "GFPAK: bad header"; return false; }
    struct Rec { uint8_t raw[0x18]; };
    std::vector<uint64_t> ph((size_t)nf);
    std::vector<Rec> recs((size_t)nf);
    uint64_t data0 = ~0ull;
    for (int i = 0; i < nf; i++) {
        ph[(size_t)i] = rd<uint64_t>(p, n, hashes + (size_t)i * 8);
        std::memcpy(recs[(size_t)i].raw, p + ftab + (size_t)i * 0x18, 0x18);
        uint64_t off;
        std::memcpy(&off, recs[(size_t)i].raw + 0x10, 8);
        data0 = std::min(data0, off);
    }
    struct Folder { uint64_t hash; std::vector<std::pair<uint64_t, int32_t>> ents; };
    std::vector<Folder> folders((size_t)nd);
    int sib_idx = -1, sib_folder = -1;
    for (int i = 0; i < nf; i++) if (ph[(size_t)i] == sibling) sib_idx = i;
    for (int f = 0; f < nd; f++) {
        uint64_t fo = rd<uint64_t>(p, n, 0x28 + (size_t)f * 8);
        folders[(size_t)f].hash = rd<uint64_t>(p, n, fo);
        int32_t cnt = rd<int32_t>(p, n, fo + 8);
        if (cnt < 0 || fo + 0x10 + (uint64_t)cnt * 0x10 > n) { err = "GFPAK: bad folder"; return false; }
        for (int k = 0; k < cnt; k++) {
            uint64_t nh = rd<uint64_t>(p, n, fo + 0x10 + (size_t)k * 0x10);
            int32_t idx = rd<int32_t>(p, n, fo + 0x10 + (size_t)k * 0x10 + 8);
            folders[(size_t)f].ents.emplace_back(nh, idx);
            if (idx == sib_idx) sib_folder = f;
        }
    }
    if (sib_folder < 0 || data0 == ~0ull || data0 > n) { err = "GFPAK: the sibling entry wasn't found"; return false; }
    // the new entries' records (LZ4 like replace_entry; the level field as the sibling's)
    std::vector<Bytes> comp;
    for (const NewEntry &e : add) {
        Bytes c((size_t)LZ4_compressBound((int)e.data.size()));
        int cn = LZ4_compress_default((const char *)e.data.data(), (char *)c.data(), (int)e.data.size(), (int)c.size());
        if (cn <= 0) { err = "LZ4 compression failed"; return false; }
        c.resize((size_t)cn);
        comp.push_back(std::move(c));
        Rec r{};
        std::memcpy(r.raw, recs[(size_t)sib_idx].raw, 2);
        uint16_t ctype = 2;
        int32_t size = (int32_t)e.data.size(), packed = cn;
        std::memcpy(r.raw + 2, &ctype, 2), std::memcpy(r.raw + 4, &size, 4), std::memcpy(r.raw + 8, &packed, 4);
        int ef = sib_folder;  // (its own folder: found, else a new one)
        if (e.folder && e.folder != folders[(size_t)sib_folder].hash) {
            ef = -1;
            for (size_t f = 0; f < folders.size(); f++) if (folders[f].hash == e.folder) ef = (int)f;
            if (ef < 0) folders.push_back(Folder{e.folder, {}}), ef = (int)folders.size() - 1;
        }
        folders[(size_t)ef].ents.emplace_back(e.name_hash, (int32_t)recs.size());
        ph.push_back(e.path_hash);
        recs.push_back(r);
    }
    // the layout: header, folder offsets, path hashes, folders, file table, data
    int32_t nf2 = (int32_t)recs.size(), nd2 = (int32_t)folders.size();
    uint64_t o = 0x28 + (uint64_t)nd2 * 8;
    uint64_t h2 = o;
    o += (uint64_t)nf2 * 8;
    std::vector<uint64_t> fo2((size_t)nd2);
    for (int f = 0; f < nd2; f++) fo2[(size_t)f] = o, o += 0x10 + folders[(size_t)f].ents.size() * 0x10;
    uint64_t ft2 = o;
    o += (uint64_t)nf2 * 0x18;
    uint64_t d2 = (o + 0xF) & ~0xFull;
    int64_t delta = (int64_t)d2 - (int64_t)data0;
    Bytes out(d2, 0);
    std::memcpy(out.data(), p, 0x10);  // (magic, version, relocated)
    std::memcpy(out.data() + 0x10, &nf2, 4), std::memcpy(out.data() + 0x14, &nd2, 4);
    std::memcpy(out.data() + 0x18, &ft2, 8), std::memcpy(out.data() + 0x20, &h2, 8);
    for (int f = 0; f < nd2; f++) std::memcpy(out.data() + 0x28 + (size_t)f * 8, &fo2[(size_t)f], 8);
    for (int i = 0; i < nf2; i++) std::memcpy(out.data() + h2 + (size_t)i * 8, &ph[(size_t)i], 8);
    for (int f = 0; f < nd2; f++) {
        uint8_t *q = out.data() + fo2[(size_t)f];
        int32_t cnt = (int32_t)folders[(size_t)f].ents.size();
        std::memcpy(q, &folders[(size_t)f].hash, 8), std::memcpy(q + 8, &cnt, 4);
        for (int k = 0; k < cnt; k++) {
            std::memcpy(q + 0x10 + (size_t)k * 0x10, &folders[(size_t)f].ents[(size_t)k].first, 8);
            std::memcpy(q + 0x10 + (size_t)k * 0x10 + 8, &folders[(size_t)f].ents[(size_t)k].second, 4);
        }
    }
    out.insert(out.end(), pack.begin() + (long)data0, pack.end());  // (the old payloads, shifted by delta)
    for (int i = 0; i < nf; i++) {
        uint64_t off;
        std::memcpy(&off, recs[(size_t)i].raw + 0x10, 8);
        off = (uint64_t)((int64_t)off + delta);
        std::memcpy(recs[(size_t)i].raw + 0x10, &off, 8);
    }
    for (size_t k = 0; k < add.size(); k++) {
        uint64_t at = (out.size() + 0xF) & ~0xFull;
        out.resize(at + comp[k].size(), 0);
        std::memcpy(out.data() + at, comp[k].data(), comp[k].size());
        std::memcpy(recs[(size_t)nf + k].raw + 0x10, &at, 8);
    }
    for (int i = 0; i < nf2; i++) std::memcpy(out.data() + ft2 + (size_t)i * 0x18, recs[(size_t)i].raw, 0x18);
    pack = std::move(out);
    return true;
}

bool Gfpak::build(const Bytes &like, uint64_t folder, const std::vector<NewEntry> &files, Bytes &out, std::string &err) {
    if (like.size() < 0x28 || std::memcmp(like.data(), "GFLXPACK", 8)) { err = "not a GFPAK"; return false; }
    uint64_t lft = rd<uint64_t>(like.data(), like.size(), 0x18);
    uint8_t lrec[2] = {like.size() > lft + 2 ? like[lft] : (uint8_t)0, like.size() > lft + 2 ? like[lft + 1] : (uint8_t)0};
    int32_t nf = (int32_t)files.size(), nd = 1;
    uint64_t h = 0x28 + 8, fo = h + (uint64_t)nf * 8, ft = fo + 0x10 + (uint64_t)nf * 0x10, d = (ft + (uint64_t)nf * 0x18 + 0xF) & ~0xFull;
    out.assign(d, 0);
    std::memcpy(out.data(), like.data(), 0x10);
    std::memcpy(out.data() + 0x10, &nf, 4), std::memcpy(out.data() + 0x14, &nd, 4);
    std::memcpy(out.data() + 0x18, &ft, 8), std::memcpy(out.data() + 0x20, &h, 8), std::memcpy(out.data() + 0x28, &fo, 8);
    std::memcpy(out.data() + fo, &folder, 8), std::memcpy(out.data() + fo + 8, &nf, 4);
    for (int32_t i = 0; i < nf; i++) {
        const NewEntry &e = files[(size_t)i];
        std::memcpy(out.data() + h + (size_t)i * 8, &e.path_hash, 8);
        std::memcpy(out.data() + fo + 0x10 + (size_t)i * 0x10, &e.name_hash, 8);
        std::memcpy(out.data() + fo + 0x10 + (size_t)i * 0x10 + 8, &i, 4);
    }
    for (int32_t i = 0; i < nf; i++) {
        const NewEntry &e = files[(size_t)i];
        Bytes c((size_t)LZ4_compressBound((int)e.data.size()));
        int cn = LZ4_compress_default((const char *)e.data.data(), (char *)c.data(), (int)e.data.size(), (int)c.size());
        if (cn <= 0) { err = "LZ4 compression failed"; return false; }
        uint64_t at = (out.size() + 0xF) & ~0xFull;
        out.resize(at + (size_t)cn, 0);
        std::memcpy(out.data() + at, c.data(), (size_t)cn);
        uint8_t r[0x18] = {};
        r[0] = lrec[0], r[1] = lrec[1];
        uint16_t ctype = 2;
        int32_t size = (int32_t)e.data.size(), packed = cn;
        std::memcpy(r + 2, &ctype, 2), std::memcpy(r + 4, &size, 4), std::memcpy(r + 8, &packed, 4), std::memcpy(r + 0x10, &at, 8);
        std::memcpy(out.data() + ft + (size_t)i * 0x18, r, 0x18);
    }
    return true;
}

}  // namespace ls
