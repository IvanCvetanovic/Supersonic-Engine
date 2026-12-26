#pragma once

// A reference from a data asset or a component to a project file (card HU16).
//
// The GUID the file's .meta sidecar holds (core/AssetDatabase.hpp) is the identity: a file that was moved is found
// again. The path is where it was when the reference was written, the fallback for a file nobody imported, and the
// text a person reads in the file.

#include "core/AssetDatabase.hpp"
#include "core/Json.hpp"

#include <string>
#include <utility>

namespace Supersonic {

struct AssetLink {
    std::string guid;
    std::string path;

    bool IsEmpty() const { return guid.empty() && path.empty(); }
    bool operator==(const AssetLink&) const = default;
};

// The path where the referenced file is now, stored back into `ref` (the GUID wins over the path, as a scene's
// reference does). An empty reference stays empty.
inline void ResolveAssetLink(AssetLink& ref) {
    if (ref.IsEmpty()) return;
    ref.path = AssetDatabase::Instance().Resolve(ref.guid, ref.path);
}

// A reference out of a JSON value: an object with a "guid" and a "path" (either may be left out), or a bare string, which is a
// path. False, leaving `out`, for anything else, a member that is neither included.
inline bool ReadAssetLink(const Json::Value& node, AssetLink& out) {
    if (node.IsString()) {
        out = AssetLink{{}, node.AsString()};
        return true;
    }
    if (!node.IsObject()) return false;
    AssetLink read;
    for (const std::string& key : node.OrderedKeys()) {
        if ((key != "guid" && key != "path") || !node[key].IsString()) return false;
        (key == "guid" ? read.guid : read.path) = node[key].AsString();
    }
    out = std::move(read);
    return true;
}

}  // namespace Supersonic
