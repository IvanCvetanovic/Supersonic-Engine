#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <entt/entt.hpp>

#include "core/Components.hpp"

namespace Supersonic {

// A map from the Tiled editor (https://www.mapeditor.org), in its JSON format, made into tilemap entities (card S35). Not TMX (XML) and not LDtk.
//
// THE ONLY PLACE A FILE IS READ is Parse, and what it is given is HOSTILE INPUT: the text is a file somebody else made, a base64 layer is a zip stream they chose, a map
// can say it is two billion tiles wide. So nothing is allocated from a number the file says before that number has been held to a cap (the cells of a layer, the cells of all the
// layers together, and what Instantiate would make of them: Measure), every index is checked, a zlib layer is
// decoded into a buffer of exactly the size the map's own dimensions call for (a stream that would be longer is refused, not grown), a tileset named by `source` is read only
// from the map's own folder (no `..`, no absolute path), and every refusal says WHICH layer or tileset it was about and why.
//
// WHAT IT UNDERSTANDS: orthogonal, finite maps; tile layers whose `data` is an array of numbers, or base64 (plain, or zlib: the layout is a little-endian uint32 per tile, row by
// row); tilesets that are one image cut in a uniform grid (no margin, no spacing), embedded in the map or named by a `.tsj` file beside it; the horizontal and vertical flip
// bits. WHAT IT REFUSES, by name: the diagonal flip (a rotated tile), infinite maps, hexagonal, isometric and staggered orientation, gzip and zstd, a tileset with margin or
// spacing or no single image (an image collection), a tile size that is not the map's, a `.tsx` tileset (XML: there is no XML reader in this engine), a gid that no tileset has.
// Group layers are walked into, in file order; object and image layers are not tile layers and are skipped, and take no draw order.
//
// What the field names, the bit positions and the byte order here were checked against: hand-written inline JSON in tests/test_tilemap.cpp, and the author's memory of Tiled's
// documentation (the planning session could not reach doc.mapeditor.org). The first map a person exports from Tiled is the test that matters, and the handoff says so.
namespace TiledImport {

struct Options {
    // Pixels a world unit is: a 16 pixel tile is one unit at 16. The entity's scale is the tile's size in world units, on all three axes for a square tile (the collider
    // takes the largest axis, so that it collides the map where it is drawn); a tile that is not square is drawn as it is and collides as a square of its longer side.
    float pixelsPerUnit{16.0f};

    // The most cells along a side of one entity. 256 x 256 is 65,536, the cap of one tilemap (TilemapComponent::kMaxCells): a bigger layer is several entities side by side.
    uint32_t chunk{256};
};

struct Tileset {
    uint32_t firstGid{1};
    std::string name;

    // The image's path, as the file says it (relative to the map's folder) joined to that folder: what the material's albedo is set to.
    std::string image;
    uint32_t columns{1};
    uint32_t tileCount{0};
    uint32_t tileWidth{0};
    uint32_t tileHeight{0};

    // What each tile (by its id in the tileset) is to the solver, from its Tiled class (or `type`, or a `collision` property): "solid", "oneway", "slope45"; everything else
    // is Empty. Present only when the tileset classifies at least one tile (then the entity has a TilemapColliderComponent); empty for a tileset that is decoration.
    std::vector<uint8_t> shapes;
};

struct Layer {
    std::string name;
    uint32_t width{0};
    uint32_t height{0};
    bool visible{true};
    float offsetX{0.0f};   // pixels, as Tiled's offsetx and offsety (the y runs DOWN in Tiled, and is turned round when the entity is placed)
    float offsetY{0.0f};

    // The draw order: this layer's index among the TILE layers, in file order (higher is drawn on top: RenderableComponent::sortKey).
    int sortKey{0};

    // One gid per cell, row-major, row 0 at the top (as Tiled and as the engine), with Tiled's flip bits still on them.
    std::vector<uint32_t> gids;
};

struct Map {
    uint32_t width{0};
    uint32_t height{0};
    uint32_t tileWidth{0};
    uint32_t tileHeight{0};
    std::vector<Tileset> tilesets;
    std::vector<Layer> layers;
};

// The most a text may be, the most cells a layer may have and the most all the layers of one map may have between them, and the most tiles a tileset may name. The text is
// 16 MiB because a layer written as an ARRAY of numbers costs about eighty times its text once parsed (the reader keeps a value for each: 7.6 MiB of text peaks at 600 MB), so
// that is 1.3 GB at the cap; a layer that is bigger than a few million cells is written as base64 (Tiled's 'Tile Layer Format'), which is a string and costs its length.
inline constexpr size_t kMaxJsonBytes = 16u * 1024u * 1024u;
inline constexpr uint64_t kMaxLayerCells = 16u * 1024u * 1024u;
inline constexpr uint64_t kMaxMapCells = 16u * 1024u * 1024u;
inline constexpr uint32_t kMaxTilesetTiles = 1u << 20;

// What Instantiate would make: the entities (one per layer, tileset and chunk that has a cell) and the cells their tilemaps hold in all (a chunk is allocated whole, so a
// layer that has one cell of each of 256 tilesets in each chunk is 256 chunks of 65,536 cells for its 256 cells).
struct Cost {
    uint64_t entities{0};
    uint64_t cells{0};
};
inline constexpr uint64_t kMaxInstancedEntities = 4096;
inline constexpr uint64_t kMaxInstancedCells = 16u * 1024u * 1024u;
Cost Measure(const Map& map, const Options& options = Options{});

// Reads a Tiled JSON map. `baseDir` is the folder the map is in, where `.tsj` tilesets are looked for and which the image paths are made relative to. False, with `error` saying what
// and where, for anything above; `out` is then empty. A map with no tile layer is a map with no layers (not an error).
bool Parse(const std::string& json, const std::string& baseDir, Map& out, std::string& error);

// Makes the entities: one per (layer, tileset) pair, in chunks of at most Options::chunk cells a side: a TransformComponent at the chunk's place with the tile's size in world units
// as its scale, a TilemapComponent holding only the cells of THAT tileset (the rest empty), a MaterialComponent with the tileset's image as its albedo, a RenderableComponent whose
// sortKey is the layer's, and, for a tileset whose tiles are classified, a TilemapColliderComponent with the table filled from the classes. Returns the entities in creation
// order.
std::vector<entt::entity> Instantiate(entt::registry& registry, const Map& map, const Options& options = Options{});

// The pieces, public for the tests that hold them by hand. Standard alphabet; whitespace between characters is skipped, '=' may only end the text; false for anything else, and
// for a result of more than `maxBytes` (decided before it is allocated).
bool DecodeBase64(const std::string& text, std::vector<uint8_t>& out, size_t maxBytes = static_cast<size_t>(-1));

} // namespace TiledImport
} // namespace Supersonic
