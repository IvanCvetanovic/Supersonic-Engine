#include "core/TiledImport.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>

#include "core/Json.hpp"
#include "core/Log.hpp"
#include "core/TileGrid.hpp"

// The zlib inflate that stb_image already carries (its implementation is compiled once, in StbImageImplementation.cpp): a Tiled layer's zlib data needs no new library.
#include <stb_image.h>

namespace Supersonic::TiledImport {

namespace {

constexpr uint32_t kFlipHorizontal = 0x80000000u;
constexpr uint32_t kFlipVertical = 0x40000000u;
constexpr uint32_t kFlipDiagonal = 0x20000000u;
constexpr uint32_t kFlipHexRotation = 0x10000000u;
constexpr uint32_t kGidMask = 0x0FFFFFFFu;

constexpr uint32_t kMaxSide = 1u << 20;             // a map is at most this many tiles along a side (and kMaxLayerCells in all)
constexpr uint32_t kMaxTileSize = 1u << 16;         // a tile is at most this many pixels
constexpr size_t kMaxTilesets = 256;
constexpr size_t kMaxLayers = 1024;
constexpr size_t kMaxExternalBytes = 8u * 1024u * 1024u;
constexpr int kMaxGroupDepth = 8;

struct Failure {
    std::string text;
};

// A number the file gave, held to being a whole number in [low, high]. NaN and everything else is not one.
bool wholeNumber(const Json::Value& value, double low, double high, uint64_t& out) {
    if (!value.IsNumber()) return false;
    const double number = value.AsNumber(0.0);
    if (!(number >= low && number <= high) || number != std::floor(number)) return false;
    out = static_cast<uint64_t>(number);
    return true;
}

bool endsWith(const std::string& text, const char* suffix) {
    const std::string tail(suffix);
    if (text.size() < tail.size()) return false;
    for (size_t i = 0; i < tail.size(); ++i) {
        const char a = text[text.size() - tail.size() + i];
        const char b = tail[i];
        if ((a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) != b) return false;
    }
    return true;
}

// A path from a file that is to be read or named: relative, inside the map's folder (no `..`, no root, no drive), not empty, no NUL.
bool pathStaysInside(const std::string& path) {
    if (path.empty() || path.find('\0') != std::string::npos) return false;
    if (path[0] == '/' || path[0] == '\\' || path.find(':') != std::string::npos) return false;
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find_first_of("/\\", start);
        if (end == std::string::npos) end = path.size();
        if (path.compare(start, end - start, "..") == 0) return false;
        start = end + 1;
    }
    return true;
}

// A path that a tileset file wrote, relative to THAT FILE's folder (`directory`, itself relative to the map's, empty for a tileset the map embeds), made relative to the map's
// folder with its `.` and `..` worked out: false for a path that has a root, a drive, a NUL or nothing in it, and for one that climbs out of the map's folder (which is where
// the engine will look for nothing of this file's).
bool resolveInside(const std::string& directory, const std::string& relative, std::string& out) {
    if (relative.empty() || relative.find('\0') != std::string::npos) return false;
    if (relative[0] == '/' || relative[0] == '\\' || relative.find(':') != std::string::npos) return false;
    std::vector<std::string> parts;
    for (const std::string* text : {&directory, &relative}) {
        size_t start = 0;
        while (start <= text->size()) {
            size_t end = text->find_first_of("/\\", start);
            if (end == std::string::npos) end = text->size();
            const std::string part = text->substr(start, end - start);
            if (part == "..") {
                if (parts.empty()) return false;
                parts.pop_back();
            } else if (!part.empty() && part != ".") {
                parts.push_back(part);
            }
            start = end + 1;
        }
    }
    if (parts.empty()) return false;
    out.clear();
    for (size_t i = 0; i < parts.size(); ++i) out += (i == 0 ? "" : "/") + parts[i];
    return true;
}

std::string join(const std::string& directory, const std::string& file) {
    if (directory.empty()) return file;
    const char last = directory.back();
    return (last == '/' || last == '\\') ? directory + file : directory + "/" + file;
}

bool readFile(const std::string& path, size_t cap, std::string& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const std::streamoff size = in.tellg();
    if (size < 0 || static_cast<uint64_t>(size) > cap) return false;
    out.resize(static_cast<size_t>(size));
    in.seekg(0);
    in.read(out.data(), size);
    return static_cast<bool>(in);
}

// What a tile of a tileset is, from the name Tiled calls it by: matched as a person types a class into Tiled (any case, and without the spaces, dashes and underscores a name
// may be broken with: "Solid", "one-way", "Slope 45"), by the letters and digits only.
TileShape shapeNamed(const std::string& name) {
    std::string letters;
    for (const char c : name) {
        if (c >= 'A' && c <= 'Z') letters += static_cast<char>(c - 'A' + 'a');
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) letters += c;
    }
    if (letters == "solid") return TileShape::Solid;
    if (letters == "oneway") return TileShape::OneWayTop;
    if (letters == "slope45") return TileShape::Slope45;
    return TileShape::Empty;
}

// The class of one entry of a tileset's "tiles": its `class`, else its `type`, else a property called `collision`.
std::string classOf(const Json::Value& tile) {
    std::string name = tile["class"].AsString("");
    if (name.empty()) name = tile["type"].AsString("");
    if (name.empty()) {
        for (const Json::Value& property : tile["properties"].AsArray()) {
            if (property["name"].AsString("") == "collision") name = property["value"].AsString("");
        }
    }
    return name;
}

// One tileset, from its JSON (embedded in the map or the contents of a .tsj). Failures say the tileset's name.
bool readTileset(const Json::Value& ts, uint64_t firstGid, const std::string& displayName, const Map& map, const std::string& baseDir, const std::string& imageDirectory, Tileset& out,
                 std::string& error) {
    const auto refuse = [&](const std::string& why) {
        error = "tileset '" + displayName + "': " + why;
        return false;
    };
    if (!ts.IsObject()) return refuse("it is not an object");
    out = Tileset{};
    out.firstGid = static_cast<uint32_t>(firstGid);
    out.name = displayName;

    if (!ts.Has("image") || !ts["image"].IsString() || ts["image"].AsString("").empty()) {
        return refuse("it has no single image (an image-collection tileset cannot be a grid atlas)");
    }
    const std::string image = ts["image"].AsString("");
    // Relative to the file that names it (the map for an embedded tileset, the .tsj for an external one), and inside the map's folder either way.
    std::string inside;
    if (!resolveInside(imageDirectory, image, inside)) return refuse("its image path '" + image + "' leaves the map's folder");
    out.image = join(baseDir, inside);

    // The engine's atlas is a uniform grid with no margin and no gap between tiles.
    uint64_t number = 0;
    if (ts.Has("margin") && (!wholeNumber(ts["margin"], 0, 1e9, number) || number != 0)) return refuse("it has a margin: the atlas is a uniform grid with no margin");
    if (ts.Has("spacing") && (!wholeNumber(ts["spacing"], 0, 1e9, number) || number != 0)) return refuse("it has spacing: the atlas is a uniform grid with no spacing");

    uint64_t tileWidth = 0, tileHeight = 0;
    if (!wholeNumber(ts["tilewidth"], 1, kMaxTileSize, tileWidth) || !wholeNumber(ts["tileheight"], 1, kMaxTileSize, tileHeight)) return refuse("its tile size is not a whole number of pixels");
    if (tileWidth != map.tileWidth || tileHeight != map.tileHeight) {
        return refuse("its tiles are " + std::to_string(tileWidth) + " x " + std::to_string(tileHeight) + " pixels and the map's are " + std::to_string(map.tileWidth) + " x " +
                      std::to_string(map.tileHeight) + ": the cells of a map are one size");
    }
    out.tileWidth = static_cast<uint32_t>(tileWidth);
    out.tileHeight = static_cast<uint32_t>(tileHeight);

    uint64_t imageWidth = 0, imageHeight = 0, columns = 0, tileCount = 0;
    const bool haveImage = wholeNumber(ts["imagewidth"], 1, 1e9, imageWidth) && wholeNumber(ts["imageheight"], 1, 1e9, imageHeight);
    if (!wholeNumber(ts["columns"], 1, kMaxTilesetTiles, columns)) {
        if (!haveImage) return refuse("it has no column count and no image size to work one out from");
        columns = imageWidth / tileWidth;
    }
    if (columns < 1 || columns > kMaxTilesetTiles) return refuse("its column count is out of range");
    if (!wholeNumber(ts["tilecount"], 1, kMaxTilesetTiles, tileCount)) {
        if (!haveImage) return refuse("it has no tile count and no image size to work one out from");
        tileCount = columns * (imageHeight / tileHeight);
    }
    if (tileCount < 1 || tileCount > kMaxTilesetTiles) return refuse("its tile count is out of range (1 to " + std::to_string(kMaxTilesetTiles) + ")");
    out.columns = static_cast<uint32_t>(columns);
    out.tileCount = static_cast<uint32_t>(tileCount);

    // The classes: the table the collider is filled from. Tiles that are not classified are Empty (decoration), once any tile is.
    std::vector<uint8_t> shapes(out.tileCount, static_cast<uint8_t>(TileShape::Empty));
    bool classified = false;
    std::vector<std::string> unknown;   // the classes that are none of the three, once each: said, and not silently a hole in the floor
    std::vector<std::string> pastTheEnd;
    for (const Json::Value& tile : ts["tiles"].AsArray()) {
        uint64_t id = 0;
        if (!wholeNumber(tile["id"], 0, kMaxTilesetTiles, id)) continue;
        const std::string name = classOf(tile);
        if (id >= out.tileCount) {
            if (!name.empty() && pastTheEnd.size() < 8) pastTheEnd.push_back(std::to_string(id));
            continue;
        }
        const TileShape shape = shapeNamed(name);
        if (shape == TileShape::Empty) {
            if (!name.empty() && unknown.size() < 8 && std::find(unknown.begin(), unknown.end(), name) == unknown.end()) unknown.push_back(name);
            continue;
        }
        shapes[static_cast<size_t>(id)] = static_cast<uint8_t>(shape);
        classified = true;
    }
    const auto list = [](const std::vector<std::string>& names) {
        std::string text;
        for (size_t i = 0; i < names.size(); ++i) text += (i == 0 ? "'" : ", '") + names[i] + "'";
        return text;
    };
    if (!unknown.empty()) {
        SUPERSONIC_LOG_WARN("TiledImport") << "Tileset '" << displayName << "': the tile class(es) " << list(unknown) << " are not ones the importer knows (solid, oneway, slope45, in any case): those tiles are not solid"
                                           << (classified ? "." : ", and nothing else of this tileset is classified, so it has no collider.");
    }
    if (!pastTheEnd.empty()) {
        SUPERSONIC_LOG_WARN("TiledImport") << "Tileset '" << displayName << "': its 'tiles' name tile id(s) " << list(pastTheEnd) << ", which the tileset's " << out.tileCount << " tiles do not have: ignored.";
    }
    if (classified) out.shapes = std::move(shapes);
    return true;
}

bool decodeGids(const Json::Value& layer, const std::string& name, uint64_t cells, std::vector<uint32_t>& gids, std::string& error) {
    const auto refuse = [&](const std::string& why) {
        error = "layer '" + name + "': " + why;
        return false;
    };
    const Json::Value& data = layer["data"];
    gids.clear();
    if (data.IsArray()) {
        const Json::Array& array = data.AsArray();
        if (array.size() != cells) return refuse("its data has " + std::to_string(array.size()) + " tiles and the layer is " + std::to_string(cells));
        gids.reserve(array.size());
        for (size_t i = 0; i < array.size(); ++i) {
            uint64_t gid = 0;
            if (!wholeNumber(array[i], 0, 4294967295.0, gid)) return refuse("tile " + std::to_string(i) + " of its data is not a tile number (a whole number from 0 to 2^32 - 1)");
            gids.push_back(static_cast<uint32_t>(gid));
        }
        return true;
    }
    if (!data.IsString()) return refuse("it has no data (an infinite map's layer has chunks, which are not read)");
    if (layer["encoding"].AsString("") != "base64") return refuse("its data is text and its encoding is not base64");

    const std::string compression = layer["compression"].AsString("");
    if (compression == "gzip" || compression == "zstd") return refuse("its data is " + compression + "-compressed: only plain and zlib base64 are read");
    if (!compression.empty() && compression != "zlib") return refuse("its compression '" + compression + "' is not one that is read");

    const uint64_t expected = cells * 4u;
    // A stream cannot be longer than the layer's own size calls for; the decode is held to it before anything is allocated.
    std::vector<uint8_t> bytes;
    const size_t limit = compression.empty() ? static_cast<size_t>(expected) : static_cast<size_t>(std::min<uint64_t>(expected * 1100u + 4096u, kMaxJsonBytes));
    if (!DecodeBase64(data.AsString(""), bytes, limit)) return refuse("its data is not base64, or is longer than the layer can be");

    if (!compression.empty()) {
        if (bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max())) return refuse("its compressed data is too large");
        // INTO A BUFFER OF THE EXACT SIZE the map calls for: stb's decoder fails when the stream would be longer (the buffer is not allowed to grow), which is what bounds a
        // zip bomb; a stream that is shorter is refused below.
        std::vector<uint8_t> inflated(static_cast<size_t>(expected));
        const int written = stbi_zlib_decode_buffer(reinterpret_cast<char*>(inflated.data()), static_cast<int>(inflated.size()), reinterpret_cast<const char*>(bytes.data()),
                                                    static_cast<int>(bytes.size()));
        if (written < 0) return refuse("its zlib data is not a valid stream, or expands to more than the layer's " + std::to_string(expected) + " bytes");
        if (static_cast<uint64_t>(written) != expected) return refuse("its zlib data inflates to " + std::to_string(written) + " bytes and the layer needs " + std::to_string(expected));
        bytes = std::move(inflated);
    }
    if (bytes.size() != expected) return refuse("its data is " + std::to_string(bytes.size()) + " bytes and the layer needs " + std::to_string(expected) + " (four a tile, little-endian)");

    gids.resize(static_cast<size_t>(cells));
    for (size_t i = 0; i < gids.size(); ++i) {
        gids[i] = static_cast<uint32_t>(bytes[i * 4]) | (static_cast<uint32_t>(bytes[i * 4 + 1]) << 8) | (static_cast<uint32_t>(bytes[i * 4 + 2]) << 16) |
                  (static_cast<uint32_t>(bytes[i * 4 + 3]) << 24);
    }
    return true;
}

// The tileset a gid belongs to: the last whose first gid is not above it (the tilesets are in ascending first gid, which Parse holds them to), or -1 below the first. A binary
// search, because a layer of millions of cells asks it of every one of them and a map may have 256 tilesets.
int ownerOf(const Map& map, uint32_t gid) {
    size_t low = 0, high = map.tilesets.size();
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (map.tilesets[middle].firstGid <= gid) low = middle + 1;
        else high = middle;
    }
    return low == 0 ? -1 : static_cast<int>(low - 1);
}

// Every gid of a layer is a tile some tileset has, with no flip the atlas cannot hold.
bool validateGids(const Layer& layer, const Map& map, std::string& error) {
    for (size_t i = 0; i < layer.gids.size(); ++i) {
        const uint32_t raw = layer.gids[i];
        const uint32_t column = static_cast<uint32_t>(i % layer.width);
        const uint32_t row = static_cast<uint32_t>(i / layer.width);
        const std::string where = "tile at column " + std::to_string(column) + " row " + std::to_string(row);
        if ((raw & kFlipDiagonal) != 0u) {
            error = "layer '" + layer.name + "': the " + where + " uses the diagonal flip (a rotated tile), which the engine's tile cells cannot hold";
            return false;
        }
        if ((raw & kFlipHexRotation) != 0u) {
            error = "layer '" + layer.name + "': the " + where + " uses the hexagonal rotation flag";
            return false;
        }
        const uint32_t gid = raw & kGidMask;
        if (gid == 0u) continue;
        const int found = ownerOf(map, gid);
        const Tileset* owner = found < 0 ? nullptr : &map.tilesets[static_cast<size_t>(found)];
        if (owner == nullptr || gid - owner->firstGid >= owner->tileCount) {
            error = "layer '" + layer.name + "': the " + where + " is gid " + std::to_string(gid) + ", which no tileset has";
            return false;
        }
    }
    return true;
}

bool readLayers(const Json::Array& layers, int depth, Map& map, int& sortKey, uint64_t& totalCells, std::string& error) {
    if (depth > kMaxGroupDepth) {
        error = "layer groups are nested more than " + std::to_string(kMaxGroupDepth) + " deep";
        return false;
    }
    for (const Json::Value& layer : layers) {
        if (!layer.IsObject()) continue;
        const std::string type = layer["type"].AsString("");
        if (type == "group") {
            if (!readLayers(layer["layers"].AsArray(), depth + 1, map, sortKey, totalCells, error)) return false;
            continue;
        }
        if (type != "tilelayer") continue;   // an object layer, an image layer: not tiles, and no draw order of ours

        if (map.layers.size() >= kMaxLayers) {
            error = "the map has more than " + std::to_string(kMaxLayers) + " tile layers";
            return false;
        }
        Layer out;
        out.name = layer["name"].AsString("layer " + std::to_string(map.layers.size()));
        if (layer.Has("chunks")) {
            error = "layer '" + out.name + "': it has chunks, which an infinite map's layers do";
            return false;
        }
        uint64_t width = 0, height = 0;
        if (!wholeNumber(layer["width"], 1, kMaxSide, width) || !wholeNumber(layer["height"], 1, kMaxSide, height)) {
            error = "layer '" + out.name + "': its width and height are not whole numbers of tiles from 1 to " + std::to_string(kMaxSide);
            return false;
        }
        if (width * height > kMaxLayerCells) {
            error = "layer '" + out.name + "': " + std::to_string(width) + " x " + std::to_string(height) + " tiles is past the size cap of " + std::to_string(kMaxLayerCells) + " cells a layer";
            return false;
        }
        // All the layers together, decided from the sizes the layers name and before any of this layer is decoded: a map may have a thousand layers, and a zlib layer of millions
        // of cells is a few thousand characters of text.
        totalCells += width * height;
        if (totalCells > kMaxMapCells) {
            error = "layer '" + out.name + "': the layers of the map hold more than " + std::to_string(kMaxMapCells) + " cells in all (this one brings it to " + std::to_string(totalCells) + ")";
            return false;
        }
        out.width = static_cast<uint32_t>(width);
        out.height = static_cast<uint32_t>(height);
        out.visible = layer["visible"].AsBool(true);
        out.offsetX = layer["offsetx"].AsFloat(0.0f);
        out.offsetY = layer["offsety"].AsFloat(0.0f);
        if (!std::isfinite(out.offsetX) || !std::isfinite(out.offsetY)) {
            error = "layer '" + out.name + "': its offset is not a number";
            return false;
        }
        out.sortKey = sortKey++;
        if (!decodeGids(layer, out.name, width * height, out.gids, error)) return false;
        if (!validateGids(out, map, error)) return false;
        map.layers.push_back(std::move(out));
    }
    return true;
}

} // namespace

bool DecodeBase64(const std::string& text, std::vector<uint8_t>& out, size_t maxBytes) {
    out.clear();
    // The alphabet's values, 255 for what is not in it.
    static const auto table = [] {
        std::array<uint8_t, 256> values{};
        values.fill(255);
        const char* const alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) values[static_cast<uint8_t>(alphabet[i])] = static_cast<uint8_t>(i);
        return values;
    }();

    // The size the text decodes to, decided from its length before a byte is stored: three bytes for every four characters, less what the padding takes.
    size_t characters = 0;
    size_t padding = 0;
    for (const char c : text) {
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
        if (c == '=') { ++padding; continue; }
        if (padding != 0 || table[static_cast<uint8_t>(c)] == 255) return false;   // '=' only ends the text; nothing else is in it
        ++characters;
    }
    if (padding > 2 || (characters + padding) % 4 != 0) return false;
    const size_t bytes = (characters / 4) * 3 + (characters % 4 == 3 ? 2 : (characters % 4 == 2 ? 1 : 0));
    if (characters % 4 == 1 || bytes > maxBytes) return false;

    out.reserve(bytes);
    uint32_t accumulator = 0;
    int bits = 0;
    for (const char c : text) {
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '=') continue;
        accumulator = (accumulator << 6) | table[static_cast<uint8_t>(c)];
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((accumulator >> bits) & 0xFFu));
        }
    }
    return true;
}

bool Parse(const std::string& json, const std::string& baseDir, Map& out, std::string& error) {
    out = Map{};
    error.clear();
    const auto fail = [&](const std::string& why) {
        out = Map{};
        error = why;
        return false;
    };

    if (json.size() > kMaxJsonBytes) return fail("the map text is " + std::to_string(json.size()) + " bytes, over the cap of " + std::to_string(kMaxJsonBytes));
    Json::Value root;
    std::string parseError;
    if (!Json::Parse(json, root, parseError)) return fail("the map is not JSON: " + parseError);
    if (!root.IsObject() || !root.Has("width") || !root.Has("height") || !root.Has("layers")) return fail("the text is not a Tiled map (an object with width, height and layers)");
    if (root.Has("type") && root["type"].AsString("") != "map") return fail("the text is a Tiled '" + root["type"].AsString("") + "', not a map");

    const std::string orientation = root["orientation"].AsString("orthogonal");
    if (orientation != "orthogonal") return fail("the map's orientation is '" + orientation + "': only orthogonal maps can be imported");
    if (root["infinite"].AsBool(false)) return fail("the map is infinite (its layers are chunks): only finite maps can be imported");

    uint64_t width = 0, height = 0, tileWidth = 0, tileHeight = 0;
    if (!wholeNumber(root["width"], 1, kMaxSide, width) || !wholeNumber(root["height"], 1, kMaxSide, height)) return fail("the map's width and height are not whole numbers of tiles from 1 to " + std::to_string(kMaxSide));
    if (width * height > kMaxLayerCells) return fail("the map is " + std::to_string(width) + " x " + std::to_string(height) + " tiles, past the size cap of " + std::to_string(kMaxLayerCells) + " cells");
    if (!wholeNumber(root["tilewidth"], 1, kMaxTileSize, tileWidth) || !wholeNumber(root["tileheight"], 1, kMaxTileSize, tileHeight)) return fail("the map's tile size is not a whole number of pixels");
    Map map;
    map.width = static_cast<uint32_t>(width);
    map.height = static_cast<uint32_t>(height);
    map.tileWidth = static_cast<uint32_t>(tileWidth);
    map.tileHeight = static_cast<uint32_t>(tileHeight);

    // The tilesets, embedded or by reference, in ascending first gid with no overlap.
    const Json::Array& tilesets = root["tilesets"].AsArray();
    if (tilesets.size() > kMaxTilesets) return fail("the map has " + std::to_string(tilesets.size()) + " tilesets, over the cap of " + std::to_string(kMaxTilesets));
    for (size_t index = 0; index < tilesets.size(); ++index) {
        const Json::Value& entry = tilesets[index];
        uint64_t firstGid = 0;
        if (!entry.IsObject() || !wholeNumber(entry["firstgid"], 1, kGidMask, firstGid)) return fail("tileset " + std::to_string(index) + " has no first gid");
        Tileset tileset;
        std::string why;
        if (entry.Has("source")) {
            const std::string source = entry["source"].AsString("");
            if (!pathStaysInside(source)) return fail("tileset " + std::to_string(index) + ": its source '" + source + "' is not a file inside the map's folder");
            if (endsWith(source, ".tsx")) return fail("tileset '" + source + "' is an XML (.tsx) tileset, which cannot be read: export it as JSON (.tsj) and point the map at that");
            if (!endsWith(source, ".tsj") && !endsWith(source, ".json")) return fail("tileset '" + source + "' is not a .tsj (JSON) file");
            std::string text;
            if (!readFile(join(baseDir, source), kMaxExternalBytes, text)) return fail("tileset '" + source + "' could not be read from the map's folder (or is over " + std::to_string(kMaxExternalBytes) + " bytes)");
            Json::Value external;
            if (!Json::Parse(text, external, why)) return fail("tileset '" + source + "' is not JSON: " + why);
            // The image is named from the tileset file's own folder: the part of the source before its last slash.
            const size_t slash = source.find_last_of("/\\");
            const std::string sourceDirectory = slash == std::string::npos ? std::string() : source.substr(0, slash);
            if (!readTileset(external, firstGid, external["name"].AsString(source), map, baseDir, sourceDirectory, tileset, why)) return fail(why);
        } else if (!readTileset(entry, firstGid, entry["name"].AsString("tileset " + std::to_string(index)), map, baseDir, std::string(), tileset, why)) {
            return fail(why);
        }
        if (!map.tilesets.empty() && tileset.firstGid < map.tilesets.back().firstGid + map.tilesets.back().tileCount) {
            return fail("tileset '" + tileset.name + "': its first gid " + std::to_string(tileset.firstGid) + " is inside the one before it");
        }
        map.tilesets.push_back(std::move(tileset));
    }

    int sortKey = 0;
    uint64_t totalCells = 0;
    if (!readLayers(root["layers"].AsArray(), 0, map, sortKey, totalCells, error)) return fail(error);

    // What it would make, at the largest chunk: refused here, so that the person who chose the file is told before anything is made.
    const Cost cost = Measure(map);
    if (cost.entities > kMaxInstancedEntities || cost.cells > kMaxInstancedCells) {
        return fail("the map would make " + std::to_string(cost.entities) + " entities holding " + std::to_string(cost.cells) + " cells of tilemap, over what an import may make (" +
                    std::to_string(kMaxInstancedEntities) + " entities, " + std::to_string(kMaxInstancedCells) + " cells): a layer that spreads many tilesets thinly over a large area is that");
    }
    out = std::move(map);
    return true;
}

namespace {

// One tilemap an import makes: the cells of ONE tileset in ONE chunk of one layer.
struct Piece {
    size_t tileset{0};
    size_t chunkIndex{0};      // the chunk's place in the layer, row-major
    uint32_t columnStart{0};
    uint32_t rowStart{0};
    uint32_t width{0};
    uint32_t height{0};
    TilemapComponent tilemap;  // empty unless the pieces are being made (and not only counted)
};

// The pieces of one layer, in no order but the chunks' (the caller puts them in the order the entities are made in): one pass over the cells, each cell's tileset found by a binary
// search and its place in its chunk's tilemap for that tileset set at once (the first version asked every tileset of every cell, and read the layer once for each).
// `make` false counts them only: no tilemap is allocated.
void piecesOf(const Layer& layer, const Map& map, uint32_t chunk, bool make, std::vector<Piece>& out) {
    std::vector<int> slotOf(map.tilesets.size(), -1);
    std::vector<size_t> slots;   // indices into `out` of the pieces of the chunk being walked
    const uint32_t across = (layer.width + chunk - 1) / chunk;
    for (uint32_t rowStart = 0; rowStart < layer.height; rowStart += chunk) {
        for (uint32_t columnStart = 0; columnStart < layer.width; columnStart += chunk) {
            const uint32_t cw = std::min(chunk, layer.width - columnStart);
            const uint32_t ch = std::min(chunk, layer.height - rowStart);
            slots.clear();
            for (uint32_t row = 0; row < ch; ++row) {
                for (uint32_t column = 0; column < cw; ++column) {
                    const uint32_t raw = layer.gids[static_cast<size_t>(rowStart + row) * layer.width + columnStart + column];
                    const uint32_t gid = raw & kGidMask;
                    if (gid == 0u) continue;
                    const int owner = ownerOf(map, gid);
                    if (owner < 0) continue;
                    if (slotOf[static_cast<size_t>(owner)] < 0) {
                        slotOf[static_cast<size_t>(owner)] = static_cast<int>(out.size());
                        slots.push_back(out.size());
                        Piece piece;
                        piece.tileset = static_cast<size_t>(owner);
                        piece.chunkIndex = static_cast<size_t>(rowStart / chunk) * across + columnStart / chunk;
                        piece.columnStart = columnStart;
                        piece.rowStart = rowStart;
                        piece.width = cw;
                        piece.height = ch;
                        if (make) {
                            const Tileset& tileset = map.tilesets[static_cast<size_t>(owner)];
                            piece.tilemap.atlasColumns = tileset.columns;
                            piece.tilemap.atlasRows = (tileset.tileCount + tileset.columns - 1) / tileset.columns;
                            piece.tilemap.Resize(cw, ch);
                        }
                        out.push_back(std::move(piece));
                    }
                    if (make) {
                        const Tileset& tileset = map.tilesets[static_cast<size_t>(owner)];
                        out[static_cast<size_t>(slotOf[static_cast<size_t>(owner)])].tilemap.Set(column, row, TilemapComponent::MakeCell(gid - tileset.firstGid, (raw & kFlipHorizontal) != 0u, (raw & kFlipVertical) != 0u));
                    }
                }
            }
            for (const size_t slot : slots) slotOf[out[slot].tileset] = -1;
        }
    }
}

uint32_t chunkOf(const Options& options) {
    // One entity holds at most one tilemap's worth (the cap), and a side of at most 256 keeps a chunk of 256 x 256 under it.
    return std::max<uint32_t>(1u, std::min<uint32_t>(options.chunk, 256u));
}

} // namespace

Cost Measure(const Map& map, const Options& options) {
    Cost cost;
    const uint32_t chunk = chunkOf(options);
    std::vector<Piece> pieces;
    for (const Layer& layer : map.layers) {
        pieces.clear();
        piecesOf(layer, map, chunk, false, pieces);
        for (const Piece& piece : pieces) {
            ++cost.entities;
            cost.cells += static_cast<uint64_t>(piece.width) * piece.height;
        }
    }
    return cost;
}

std::vector<entt::entity> Instantiate(entt::registry& registry, const Map& map, const Options& options) {
    std::vector<entt::entity> made;
    const float pixelsPerUnit = std::isfinite(options.pixelsPerUnit) && options.pixelsPerUnit > 0.0f ? options.pixelsPerUnit : 16.0f;
    const uint32_t chunk = chunkOf(options);
    bool warnedNonSquare = false;

    // The same limits as Parse, for the options the caller chose (smaller chunks are more entities), BEFORE anything is allocated or made: a map past them makes nothing.
    const Cost cost = Measure(map, options);
    if (cost.entities > kMaxInstancedEntities || cost.cells > kMaxInstancedCells) {
        SUPERSONIC_LOG_ERROR("TiledImport") << "The map would make " << cost.entities << " entities holding " << cost.cells << " cells of tilemap, over what an import may make ("
                                            << kMaxInstancedEntities << " entities, " << kMaxInstancedCells << " cells): nothing was made.";
        return made;
    }

    std::vector<Piece> pieces;
    for (const Layer& layer : map.layers) {
        pieces.clear();
        piecesOf(layer, map, chunk, true, pieces);
        // The order the entities are made in: by tileset, then by chunk, row-major.
        std::stable_sort(pieces.begin(), pieces.end(), [](const Piece& a, const Piece& b) { return a.tileset != b.tileset ? a.tileset < b.tileset : a.chunkIndex < b.chunkIndex; });
        size_t usedCount = 0;
        for (size_t i = 0; i < pieces.size(); ++i) usedCount += (i == 0 || pieces[i].tileset != pieces[i - 1].tileset) ? 1u : 0u;

        for (Piece& piece : pieces) {
            const Tileset& tileset = map.tilesets[piece.tileset];
            const entt::entity entity = registry.create();
            std::string name = layer.name;
            if (usedCount > 1) name += " [" + tileset.name + "]";
            if (layer.width > chunk || layer.height > chunk) name += " (" + std::to_string(piece.columnStart / chunk) + "," + std::to_string(piece.rowStart / chunk) + ")";
            registry.emplace<TagComponent>(entity, name);
            const float unitX = static_cast<float>(map.tileWidth) / pixelsPerUnit;
            const float unitY = static_cast<float>(map.tileHeight) / pixelsPerUnit;
            auto& transform = registry.emplace<TransformComponent>(entity);
            // The map hangs from its origin (row 0 at the top, rows running down -y), and Tiled's layer offsets run down too.
            transform.position = glm::vec3(static_cast<float>(piece.columnStart) * unitX + layer.offsetX / pixelsPerUnit,
                                           -static_cast<float>(piece.rowStart) * unitY - layer.offsetY / pixelsPerUnit, 0.0f);
            // The collider collides a map at its LARGEST axis scale (a cell stays a unit square: PhysicsSystem's tile gather), z included, so z carries the tile's size too:
            // with z left at 1 a tile smaller than a unit (8 pixels at 16 a unit, 16 at 32) was drawn at its size and collided as a whole unit. A tile that is not square
            // is drawn as the rectangle it is and collided as a square of its longer side; a tileset that classifies its tiles says so, once.
            transform.scale = glm::vec3(unitX, unitY, std::max(unitX, unitY));
            if (unitX != unitY && !tileset.shapes.empty() && !warnedNonSquare) {
                warnedNonSquare = true;
                SUPERSONIC_LOG_WARN("TiledImport") << "The map's tiles are " << map.tileWidth << " x " << map.tileHeight << " pixels, not square: they are drawn as they are and collide as squares of the longer side (" << std::max(unitX, unitY) << " units).";
            }
            registry.emplace<TilemapComponent>(entity, std::move(piece.tilemap));
            registry.emplace<MaterialComponent>(entity).albedoTexturePath = tileset.image;
            auto& renderable = registry.emplace<RenderableComponent>(entity);
            renderable.sortKey = layer.sortKey;
            renderable.isVisible = layer.visible;
            if (!tileset.shapes.empty()) registry.emplace<TilemapColliderComponent>(entity).shapes = tileset.shapes;
            made.push_back(entity);
        }
    }
    return made;
}

} // namespace Supersonic::TiledImport
