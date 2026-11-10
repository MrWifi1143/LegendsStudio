#include "trtml.h"

#include "../fb/flatbuf.h"
#include "../fb/grow.h"

namespace ls {

static std::vector<std::string> strings_of(const fb::Table &t, int f) {
    std::vector<std::string> out;
    fb::Vec v = t.vec(f);
    for (uint32_t i = 0; v && v.fits(4) && i < v.count; i++) out.emplace_back(v.string(i));
    return out;
}

bool Timeline::parse(const Bytes &b) {
    *this = Timeline();
    fb::Table r = fb::Table::root(fb::Buf{b.data(), b.size()});
    if (!r.ok) return false;
    length = r.scalar<uint32_t>(1), scenes = strings_of(r, 6), effects = strings_of(r, 7);
    fb::Vec ts = r.vec(0);
    for (uint32_t i = 0; ts && ts.fits(4) && i < ts.count; i++) {
        fb::Table t = ts.table(i);
        if (!t.ok) continue;
        TlTrack tr;
        tr.name = std::string(t.string(0)), tr.kind = t.scalar<uint32_t>(5);
        fb::Vec ls = t.vec(2);
        for (uint32_t l = 0; ls && ls.fits(4) && l < ls.count; l++) {
            fb::Vec cs = ls.table(l).vec(2);
            for (uint32_t c = 0; cs && cs.fits(4) && c < cs.count; c++) {
                fb::Table ct = cs.table(c);
                if (!ct.ok) continue;
                TlClip clip;
                clip.target = std::string(ct.string(0)), clip.command = std::string(ct.string(1));
                clip.start = ct.scalar<uint32_t>(2), clip.end = ct.scalar<uint32_t>(3);
                clip.lane = (int)l, clip.index = (int)c;
                if (uint16_t fo = ct.field_off(2)) clip.at_start = ct.pos + fo;
                if (uint16_t fo = ct.field_off(3)) clip.at_end = ct.pos + fo;
                fb::Vec ps = ct.vec(9);
                for (uint32_t p = 0; ps && ps.fits(4) && p < ps.count; p++) clip.params.emplace_back(ps.table(p).string(0));
                tr.clips.push_back(std::move(clip));
            }
        }
        tracks.push_back(std::move(tr));
    }
    return true;
}

// what a copy gets of its own: a clip {0 target, 1 command (strings), 2 start, 3 end, 4 / 5 flags, 9 [param]};
// a track {0 name, 2 [lane {2 [clip]}], 3 [{name, name}] (shared), 5 kind}
static fb::GrowShape clip_shape() {
    fb::GrowShape c;
    c.strs = {0, 1}, c.share = {9};
    return c;
}

static fb::GrowShape track_shape() {
    fb::GrowShape clips = clip_shape();
    clips.list = true;
    fb::GrowShape lanes;
    lanes.list = true, lanes.deep[2] = clips;
    fb::GrowShape t;
    t.strs = {0}, t.share = {3}, t.deep[2] = lanes;
    return t;
}

static bool grown(Bytes &b, const std::vector<fb::Step> &path, int vf, uint32_t idx, const fb::GrowShape &sh, std::string &err) {
    Bytes out;
    std::vector<size_t> made;
    if (!fb::grow_at(b, path, vf, {idx}, sh, out, made, err)) return false;
    b = std::move(out);
    return true;
}

bool timeline_copy_clip(Bytes &b, int track, int lane, int clip, std::string &err) {
    return grown(b, {{0, track}, {2, lane}}, 2, (uint32_t)clip, clip_shape(), err);
}

bool timeline_remove_clip(Bytes &b, int track, int lane, int clip, std::string &err) {
    return fb::remove_at(b, {{0, track}, {2, lane}}, 2, (uint32_t)clip, err);
}

bool timeline_copy_track(Bytes &b, int track, std::string &err) { return grown(b, {}, 0, (uint32_t)track, track_shape(), err); }

bool timeline_remove_track(Bytes &b, int track, std::string &err) { return fb::remove_at(b, {}, 0, (uint32_t)track, err); }

}  // namespace ls
