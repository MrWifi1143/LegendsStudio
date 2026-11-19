#include "material.h"

#include <cstring>

#include "../fb/flatbuf.h"
#include "model.h"

namespace ls {

bool parse_materials(const Bytes &data, const std::string &path, std::vector<Material> &out, std::string &err) {
    fb::Table r = fb::Table::root(fb::Buf{data.data(), data.size()});
    fb::Vec mats = r.vec(1);
    if (!r.ok || !mats.fits(4)) { err = path + ": not a material file"; return false; }
    std::string dir = path_dir(path);
    for (uint32_t i = 0; i < mats.count; i++) {
        fb::Table m = mats.table(i);
        Material mt;
        mt.name = m.string(0), mt.render = m.string(15), mt.file = path;
        fb::Vec sh = m.vec(1);
        for (uint32_t k = 0; k < sh.count && sh.fits(4); k++) {
            fb::Table s = sh.table(k);
            if (mt.shader.empty()) mt.shader = s.string(0);
            fb::Vec opts = s.vec(1);
            for (uint32_t q = 0; q < opts.count && opts.fits(4); q++) mt.options[std::string(opts.table(q).string(0))] = opts.table(q).string(1);
        }
        fb::Vec tex = m.vec(2), smp = m.vec(3);
        for (uint32_t k = 0; k < tex.count && tex.fits(4); k++) {
            fb::Table t = tex.table(k);
            std::string f(t.string(1));
            if (!f.empty()) mt.textures[std::string(t.string(0))] = path_normalize(dir + f);
            uint32_t si = t.scalar<uint32_t>(2);
            if (si < smp.count && smp.fits(4)) mt.wrap[std::string(t.string(0))] = {smp.table(si).scalar<int32_t>(9), smp.table(si).scalar<int32_t>(10)};
        }
        fb::Vec fl = m.vec(4);
        for (uint32_t k = 0; k < fl.count && fl.fits(4); k++) mt.floats[std::string(fl.table(k).string(0))] = fl.table(k).scalar<float>(1);
        fb::Vec in = m.vec(9);
        for (uint32_t k = 0; k < in.count && in.fits(4); k++) mt.ints[std::string(in.table(k).string(0))] = in.table(k).scalar<int32_t>(1);
        fb::Vec v4 = m.vec(7);
        for (uint32_t k = 0; k < v4.count && v4.fits(4); k++) {
            fb::Table t = v4.table(k);
            std::array<float, 4> v = {0, 0, 0, 0};
            std::string key(t.string(0));
            if (uint16_t o = t.field_off(1); o && t.pos + o + 16 <= t.b.n) std::memcpy(v.data(), t.b.p + t.pos + o, 16), mt.vec4_at[key] = (int64_t)(t.pos + o);
            mt.vec4s[key] = v;
        }
        out.push_back(std::move(mt));
    }
    return true;
}

bool load_materials(Game &g, const std::string &trmdl, std::map<std::string, Material> &out, std::string &err) {
    int fi = g.find(fnv1a64(trmdl));
    Bytes b;
    if (fi < 0 || !g.read(g.files()[fi], b, err)) { if (fi < 0) err = "no file " + trmdl; return false; }
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    fb::Vec files = r.vec(3);
    std::string dir = path_dir(trmdl);
    for (uint32_t i = 0; i < files.count && files.fits(4); i++) {
        std::string p = path_normalize(dir + std::string(files.string(i)));
        int mi = g.find(fnv1a64(p));
        Bytes mb;
        std::vector<Material> ms;
        std::string e2;
        if (mi < 0 || !g.read(g.files()[mi], mb, e2) || !parse_materials(mb, p, ms, e2)) continue;
        for (Material &m : ms) out.emplace(m.name, std::move(m));
    }
    return true;
}

}  // namespace ls
