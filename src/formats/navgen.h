// Navigation meshes generated from collision, as Source's Hammer makes its nav: Recast (third_party/recastnavigation)
// voxelizes the triangles, keeps what an agent can stand on (slope, step height, head room), erodes it by the agent's
// radius - walls and solid props cut out -, and traces it into convex polygons; those become the Havok navmesh's faces
// (formats/hknav.h: wound as the game's, edges linked to their opposite, a face tree and a cluster graph of their own).
#pragma once
#include <array>
#include <string>
#include <vector>

#include "../core/bytes.h"
#include "hknav.h"

namespace ls {

class Game;

struct NavAgent {
    float radius = 0.1f;   // eroded this far from walls and obstacles (metres) - as the games' own navmeshes (erosionRadius 0.1): their
                           // runtime keeps each character off the edges by its own size (more erosion makes people hook round corners)
    float height = 1.8f;   // head room
    float climb = 0.4f;    // steps up to this high
    float slope = 45.f;    // steepest walkable slope (degrees)
    float cell = 0;        // voxel size (0: from the area - 0.1 m for a room, coarser for a big map)
    float cell_h = 0;      // voxel height (0: 0.05 m, more for very tall maps)
    int max_verts = 12;    // corners per face at most
    float max_edge = 3.f;  // outline edges split past this length (no long slivers)
};

struct NavGenInput {
    std::vector<float> tris;                  // 9 floats per triangle (world metres, y up)
    std::vector<std::array<float, 3>> seeds;  // when given: only the walkable area reached from these spots is kept
    bool clip = false;
    float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};  // (clip: only this box)
};

// a solid box's 12 triangles (both its faces: the walls stop the agent from either side)
void navgen_box(const std::array<float, 6> &box, std::vector<float> &tris);
// the triangles of a .glb / .gltf / .obj (scale), of a .trcol (local file), appended
bool navgen_load(const std::string &path, float scale, std::vector<float> &tris, std::string &err);
// the navmesh: faces, edges, vertices (heights from the detail mesh) - and its tree and aabb; log: numbers
bool navgen_build(const NavGenInput &in, const NavAgent &a, bool za, HkNavMesh &out, std::string &log, std::string &err);
// Ramps over steps (Arceus: its player doesn't step up stairs - 0.25 m risers stop it): the collision's floors on a grid
// (`cell` m), and in front of every rise of up to `climb` a slope of `slope` degrees up to its edge (spread from neighbour to
// neighbour, never across a rise higher than `climb` - walls and ledges get none): where that lifts the ground, triangles
// to add to the collision, so stairs become ramps lying on their step edges. Flat floors and real slopes give none.
void navgen_step_ramps(const std::vector<float> &tris, float climb, float slope, float cell, std::vector<float> &ramps, int &cells);
// the whole .trnm (Z-A: container on t1_i003's; Arceus: one tagfile on ha_area00_s01's types), its cluster graph made
bool navgen_file(Game &g, HkNavMesh mesh, Bytes &out, std::string &err);
// an OBJ of the faces (to look at)
bool navgen_obj(const HkNavMesh &m, const std::string &path);

}  // namespace ls
