/* FR : Géométrie des blocs #AMG (parties des modèles #AMO) : os, groupes par matériau, bandes de triangles, sommets, poids ; lecture bornée. */
/* Geometry of the "#AMG" blocks of SLPS-25174 models (agent 3d, see
 * docs: team2/out/3d/AMG_FORMAT.md). Offsets are relative to the start of
 * the #AMG block, little-endian.
 *
 *   +0x00 "#AMG", +0x04 u32 0x20, +0x0c u32 2, +0x10 u32 bones,
 *   +0x14 u32 offset of the bone records, +0x18 u32 textures used,
 *   +0x1c u32 offset of the bone names (32 bytes each, one per bone).
 *
 * Bone record (0x50): quaternion x,y,z,w; translation x,y,z,1; scale
 * x,y,z,1 (floats); u32 flags; u32 data offset (0: none); u32 child,
 * sibling, parent (offsets of records, 0: none); 3 x u32 0.
 * Local matrix = T * R * S, world = parent world * local.
 *
 * Bone data: u32 node id, u32 geometry offset (0: none), u32 weight lists
 * offset (0: none), u32 bounding box offset (min, max, centre: 3 x 4 floats).
 *
 * Geometry: u32 groups, u32 table offset (relative to the geometry, 0x10);
 * table: u32 offset of each group, relative to the geometry.
 * Group: u32 flags (bit 0 normal, bit 1 colour, bit 2 texture coordinates:
 * 1 to 3 quadwords per vertex, in the order position, normal or colour,
 * texture coordinates), u32 flags again, u32 texture index in the model's
 * #AMT (0xffffffff: none), u32 0xffffffff; 4 floats (bounding sphere);
 * 4 floats (diffuse colour 0..1); 4 floats (GS colour, 128 = 1.0);
 * GS registers as A+D pairs (COLCLAMP, CLAMP_1, ALPHA_1, ...) up to a DMA
 * tag "ret" whose quadwords are the VIF1 stream: per batch an UNPACK V4-32
 * of 1 + stride * n quadwords at VU1 address 0 (TOPS-relative), the first
 * quadword {u32 mode, u32 n, 0, 0}, then MSCAL 8 (first batch) or MSCNT.
 * Each batch is one triangle strip of n vertices (VU1 microcode, ⚠ see the
 * format document for what "mode" changes).
 *
 * Weight lists (skinning done by the EE in the packets): u32 0,0,0, n; n
 * entries of 0x20 bytes {float weight, u32 count, u32 offset, ...}; count
 * vertices of 0x20 bytes {float x,y,z in the bone's space, u32 offset of
 * the position quadword in the packets, float nx,ny,nz, 0}.
 * Vertices reached by weight lists are stored in model space (bind pose);
 * the others in the space of the bone owning their group. */
#ifndef DBZ_AMG_H
#define DBZ_AMG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DBZ_AMG_MAX_BONES 1024
#define DBZ_AMG_MAX_GROUPS_PER_BONE 4096
#define DBZ_AMG_MAX_VERTICES (1u << 22)
#define DBZ_AMG_NO_TEXTURE 0xffffffffu

enum {
    DBZ_AMG_HAS_NORMAL = 1u,
    DBZ_AMG_HAS_COLOR = 2u,
    DBZ_AMG_HAS_UV = 4u
};

typedef struct DbzAmgBone {
    float q[4], t[4], s[4];
    uint32_t flags;
    uint32_t record;           /* offset of the record */
    uint32_t data;             /* offset of the bone data (0: none) */
    int32_t parent;            /* index, -1: root */
    uint32_t node;             /* first word of the bone data */
    uint32_t lists;            /* offset of the weight lists (0: none) */
    float world[16];           /* bind pose, row-major 4x4 (column vectors) */
    char name[33];
} DbzAmgBone;

typedef struct DbzAmgGroup {
    uint32_t bone;             /* owner */
    uint32_t offset;           /* offset of the group header */
    uint32_t flags, flags2;
    uint32_t texture;          /* DBZ_AMG_NO_TEXTURE: none */
    uint32_t stride;           /* quadwords per vertex (1..3) */
    float sphere[4], diffuse[4], gs_color[4];
    uint64_t regs[16][2];      /* A+D pairs {data, register} */
    uint32_t reg_count;
    uint32_t first_strip, strip_count;
    uint32_t first_vertex, vertex_count;
} DbzAmgGroup;

typedef struct DbzAmgStrip {
    uint32_t group;
    uint32_t first, count;     /* vertices */
    uint32_t mode;             /* first word of the batch header */
    uint32_t offset;           /* offset of the batch header quadword */
} DbzAmgStrip;

typedef struct DbzAmgVertex {
    float pos[3];              /* as stored (model space if skinned, else owner bone space) */
    float nrm[3];              /* (0,0,0) without normal */
    float uv[2];               /* s, t (GS: t down) */
    float rgba[4];             /* vertex colour, (1,1,1,1) without */
    uint32_t offset;           /* offset of the position quadword */
    uint32_t group;
    uint8_t skinned;           /* reached by at least one weight list */
} DbzAmgVertex;

typedef struct DbzAmgWeight {
    uint32_t vertex;           /* index in vertices */
    uint32_t bone;
    float weight;
    float pos[3], nrm[3];      /* in the bone's space */
    uint32_t offset;           /* offset of the entry */
} DbzAmgWeight;

typedef struct DbzAmg {
    uint32_t size;
    uint32_t textures_used;    /* header +0x18 */
    uint32_t bone_count;
    DbzAmgBone* bones;
    uint32_t group_count;
    DbzAmgGroup* groups;
    uint32_t strip_count;
    DbzAmgStrip* strips;
    uint32_t vertex_count;
    DbzAmgVertex* vertices;
    uint32_t weight_count;
    DbzAmgWeight* weights;
    uint32_t weights_unmatched; /* list entries whose offset is not a vertex */
} DbzAmg;

/* Decodes the #AMG at data[0..size). 1 on success (free with dbz_amg_free),
 * 0 and a message in err on any inconsistency (nothing to free). */
int dbz_amg_decode(const uint8_t* data, size_t size, DbzAmg* out, char* err, size_t errsz);
void dbz_amg_free(DbzAmg* m);

/* Bind pose in model space: positions (3 floats each) and unit normals
 * (3 floats each, zero without a normal) for every vertex. */
void dbz_amg_bind_pose(const DbzAmg* m, float* pos, float* nrm);

/* Number of triangles of strip s (count - 2, or 0). */
static inline uint32_t dbz_amg_strip_triangles(const DbzAmgStrip* s) { return s->count >= 3 ? s->count - 2 : 0; }

/* Triangle k of a strip, in drawing order: vertices first+k, first+k+1,
 * first+k+2; odd k swapped (k+1, k) so that all triangles keep the winding
 * of the first one. Returns 0 if the triangle is degenerate (two equal
 * positions as stored). */
int dbz_amg_strip_triangle(const DbzAmg* m, const DbzAmgStrip* s, uint32_t k, uint32_t v[3]);

/* Rewrites, in place, vertex i of the decoded block data[0..size) (same
 * layout: the block keeps its size). pos / nrm are in model space, bind
 * pose (as returned by dbz_amg_bind_pose); they are stored in the vertex's
 * own space, and its weight-list entries are rewritten so that every bone
 * still places it there (bone-space value = inverse bone matrix * model
 * value). nrm / uv may be NULL (kept). Does not update m. 1 on success. */
int dbz_amg_set_vertex(uint8_t* data, size_t size, const DbzAmg* m, uint32_t i,
                       const float pos[3], const float* nrm, const float* uv);

#ifdef __cplusplus
}
#endif

#endif
