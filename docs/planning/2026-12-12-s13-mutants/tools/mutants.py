# The mutants of S13 stage 3 (a HUD image by asset path): (id, file, old, new, what it breaks, and optionally the suites that can see it).
# Each is applied to the scratch worktree, built, and the suites are run; the harness records which fail.
UF = 'src/core/UIImageFiles.cpp'
US = 'src/core/UISystem.cpp'
CODEC = 'src/core/ComponentCodec.cpp'
AR = 'src/core/AssetRepointer.cpp'
ST = 'src/renderer/UIImageStore.cpp'
GP = ['test_gpupass']

M = []
def m(id, file, old, new, what, suites=None):
    M.append(dict(id=id, file=file, old=old, new=new, what=what, suites=suites))

# ---- UIImageFiles::Load: the decode and what the .meta asks
m('s3-load-ignores-nearest', UF, 'out.nearest = settings.filter == AssetDatabase::TextureFilter::Nearest;', 'out.nearest = false;', 'a .meta asking for Nearest is not heard (pixel art comes out smooth)')
m('s3-load-always-nearest', UF, 'out.nearest = settings.filter == AssetDatabase::TextureFilter::Nearest;', 'out.nearest = true;', 'every image is Nearest whatever its .meta says')
m('s3-load-skips-alpha-fix', UF, 'if (settings.fixAlphaBorder) {', 'if (settings.fixAlphaBorder && width < 0) {', 'the alpha-border fix the .meta asks for is never applied')
m('s3-load-always-alpha-fix', UF, 'if (settings.fixAlphaBorder) {', 'if (true) {', 'the alpha-border fix is applied to every image, asked or not')
m('s3-load-meta-of-another-file', UF, 'AssetDatabase::TextureSettingsForAsset(path);', 'AssetDatabase::TextureSettingsForAsset(path + ".none");', 'the settings are read from a file that is not the image')
m('s3-load-width-is-height', UF, 'out.width = static_cast<uint32_t>(width);', 'out.width = static_cast<uint32_t>(height);', 'the width reported is the height')
m('s3-load-height-is-width', UF, 'out.height = static_cast<uint32_t>(height);', 'out.height = static_cast<uint32_t>(width);', 'the height reported is the width')
m('s3-load-short-pixels', UF, 'out.rgba.assign(decoded.get(), decoded.get() + static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);', 'out.rgba.assign(decoded.get(), decoded.get() + static_cast<size_t>(width) * static_cast<size_t>(height) * 3u);', 'the pixels handed over are three quarters of the image')
m('s3-load-empty-path-tried', UF, 'if (path.empty()) return fail("the path is empty");', '', 'an empty path is not refused before the decoder is asked')
m('s3-load-ignores-reason-out', UF, 'if (reason != nullptr) *reason = why;', 'if (reason != nullptr) *reason = why.substr(0, 0);', 'the reason a load failed is dropped')
m('s3-load-success-on-undecoded', UF, 'if (!decoded || width <= 0 || height <= 0) {', 'if (false) {', 'a file that does not decode is carried on with (a null decode is dereferenced)')
m('s3-load-zero-size-ok', UF, 'if (!decoded || width <= 0 || height <= 0) {', 'if (!decoded) {', 'a decode of zero size is accepted')

# ---- UISystem: which picture, which size, and the prefetch
m('s3-draw-texture-wins', US, 'texture = info.texture;', 'texture = image.texture != 0 ? image.texture : info.texture;', 'the generated handle is not ignored while a path is set')
m('s3-draw-resolver-for-every-image', US, 'if (!image.path.empty()) {\n            UIImageInfo info;', 'if (true) {\n            UIImageInfo info;', 'a handle image with no path is asked of the resolver too (and loses its handle)')
m('s3-draw-size-always-file', US, 'if (!(textureSize.x > 0.0f && textureSize.y > 0.0f)) textureSize = info.size;', 'textureSize = info.size;', 'the file size overrides an authored texture size')
m('s3-draw-size-never-file', US, 'if (!(textureSize.x > 0.0f && textureSize.y > 0.0f)) textureSize = info.size;', '', 'the file size is not used when the authored one is zero (a path image never slices)')
m('s3-draw-size-needs-both-zero', US, 'if (!(textureSize.x > 0.0f && textureSize.y > 0.0f)) textureSize = info.size;', 'if (!(textureSize.x > 0.0f || textureSize.y > 0.0f)) textureSize = info.size;', 'a half-authored size (one axis zero) is kept, so the slice divides by zero')
m('s3-draw-size-written-back', US, 'if (texture == 0) continue;   // unreadable, or no resolver, or still being read: nothing to draw', 'if (texture == 0) continue;\n        image.textureSize = textureSize;', 'the derived size is written back into the component (the scene would keep a number that goes stale)')
m('s3-draw-no-resolver-draws-handle', US, 'UIImageInfo info;\n            if (const UIImageResolver*', 'UIImageInfo info{image.texture, image.textureSize};\n            if (const UIImageResolver*', 'with no resolver a path image falls back to its handle')
m('s3-draw-empty-resolver-called', US, 'resolver != nullptr && *resolver) info =', 'resolver != nullptr) info =', 'an empty std::function in the context is called (bad_function_call)')
m('s3-draw-path-image-skipped', US, 'if (image.path.empty() && image.texture == 0) continue;', 'if (image.texture == 0) continue;', 'a path image with no handle is skipped before it is resolved')
m('s3-draw-path-handle-image-skipped', US, 'if (image.path.empty() && image.texture == 0) continue;', 'if (image.texture == 0 || !image.path.empty()) continue;', 'a path image is never drawn')
m('s3-draw-texture-zero-drawn', US, 'if (texture == 0) continue;   // unreadable, or no resolver, or still being read: nothing to draw', '', 'a picture that could not be read is drawn with handle zero')
m('s3-draw-slice-uses-component-size', US, 'UICanvas::SliceNine(rect, textureSize,', 'UICanvas::SliceNine(rect, image.textureSize,', 'the slice is cut against the component\'s size, not the resolved one')
m('s3-draw-sliced-uses-handle', US, 'draw->AddImage(static_cast<ImTextureID>(texture),\n                               toVec(patches[i].rect.min)', 'draw->AddImage(static_cast<ImTextureID>(image.texture),\n                               toVec(patches[i].rect.min)', 'a sliced path image draws the component\'s handle')
m('s3-draw-rounded-uses-handle', US, 'draw->AddImageRounded(static_cast<ImTextureID>(texture),', 'draw->AddImageRounded(static_cast<ImTextureID>(image.texture),', 'a rounded path image draws the component\'s handle')
m('s3-draw-plain-uses-handle', US, 'draw->AddImage(static_cast<ImTextureID>(texture),\n                           toVec(rect.min), toVec(rect.max),\n                           toVec(image.uvMin)', 'draw->AddImage(static_cast<ImTextureID>(image.texture),\n                           toVec(rect.min), toVec(rect.max),\n                           toVec(image.uvMin)', 'a plain path image draws the component\'s handle')
m('s3-prefetch-asks-nothing', US, 'if (!image.path.empty()) (*resolver)(image.path);', 'if (image.path.empty()) (*resolver)(image.path);', 'the prefetch asks for the images with no path and not for the ones with')
m('s3-prefetch-asks-empty', US, 'if (!image.path.empty()) (*resolver)(image.path);', '(*resolver)(image.path);', 'the prefetch asks for an empty path too')
m('s3-prefetch-null-resolver', US, 'if (resolver == nullptr || !*resolver) return;\n    for (const auto [entity, image]', 'if (!*resolver) return;\n    for (const auto [entity, image]', 'the prefetch dereferences a context with no resolver')
m('s3-prefetch-empty-resolver', US, 'if (resolver == nullptr || !*resolver) return;\n    for (const auto [entity, image]', 'if (resolver == nullptr) return;\n    for (const auto [entity, image]', 'the prefetch calls an empty resolver')

m('s3-draw-nearest-not-read', US, 'nearest = info.nearest;', '', 'the resolver\'s filter is not read', ['test_uilayer'])
m('s3-draw-nearest-ignored', US, 'const bool crisp = nearest && platform', 'const bool crisp = false && nearest && platform', 'a Nearest picture is drawn with the backend\'s linear sampler (what the first version of the card did, unseen)', ['test_uilayer', 'test_gpupass'])
m('s3-draw-everything-crisp', US, 'const bool crisp = nearest && platform', 'const bool crisp = (nearest || !nearest) && platform', 'every path picture is drawn with the nearest sampler', ['test_uilayer', 'test_gpupass'])
m('s3-draw-crisp-not-restored', US, 'if (crisp) draw->AddCallback(platform.DrawCallback_SetSamplerLinear, nullptr);', '', 'the sampler is left on nearest for whatever is drawn next (a linear picture after it comes out crisp, and so does text)', ['test_uilayer', 'test_gpupass'])
m('s3-draw-crisp-no-switch-on', US, 'if (crisp) draw->AddCallback(platform.DrawCallback_SetSamplerNearest, nullptr);', '', 'the switch back to linear is made and the switch to nearest is not', ['test_uilayer', 'test_gpupass'])
m('s3-draw-crisp-null-callbacks', US, 'nearest && platform.DrawCallback_SetSamplerNearest != nullptr && platform.DrawCallback_SetSamplerLinear != nullptr;', 'nearest;', 'a draw with no backend callbacks adds null ones to the list', ['test_uilayer'])

# ---- the codec's UIImage key
m('s3-codec-no-guid', CODEC, 'writeAssetRef(out, indent, "Path", image->path, ",\\n");', 'out << indent << "  \\"Path\\": \\"" << image->path << "\\",\\n";', 'the path is written without the file\'s identity, so a renamed PNG is not followed')
m('s3-codec-writes-zero-texturesize', CODEC, 'if (image->textureSize.x != 0.0f || image->textureSize.y != 0.0f) {', 'if (true) {', 'a derived (zero) texture size is written')
m('s3-codec-texturesize-both', CODEC, 'if (image->textureSize.x != 0.0f || image->textureSize.y != 0.0f) {', 'if (image->textureSize.x != 0.0f && image->textureSize.y != 0.0f) {', 'a texture size authored on one axis is not written')
m('s3-codec-border-swapped', CODEC, 'jsonSafe(image->border.left, "UIImage") << ", " << jsonSafe(image->border.top, "UIImage")', 'jsonSafe(image->border.top, "UIImage") << ", " << jsonSafe(image->border.left, "UIImage")', 'the border is written top first')
m('s3-codec-visible-inverted', CODEC, '(image->visible ? "true" : "false") << "\\n";\n        out << indent << "},\\n";\n    }\n\n    // Written whenever it is present, including at zero.', '(image->visible ? "false" : "true") << "\\n";\n        out << indent << "},\\n";\n    }\n\n    // Written whenever it is present, including at zero.', 'visibility is written inverted')
m('s3-codec-tint-alpha', CODEC, '<< jsonSafe(image->tint.z, "UIImage") << ", " << jsonSafe(image->tint.w, "UIImage") << "],\\n";\n        out << indent << "  \\"CornerRadius\\"', '<< jsonSafe(image->tint.z, "UIImage") << ", " << jsonSafe(image->tint.z, "UIImage") << "],\\n";\n        out << indent << "  \\"CornerRadius\\"', 'the tint\'s alpha is written as its blue')
m('s3-codec-corner-dropped', CODEC, '"  \\"CornerRadius\\": " << jsonSafe(image->cornerRadius, "UIImage") << ",\\n";', '"  \\"CornerRadius\\": " << 0 << ",\\n";', 'the corner radius is written as zero')
m('s3-codec-uvmax-from-uvmin', CODEC, '"  \\"UvMax\\": [" << jsonSafe(image->uvMax.x, "UIImage") << ", " << jsonSafe(image->uvMax.y, "UIImage")', '"  \\"UvMax\\": [" << jsonSafe(image->uvMin.x, "UIImage") << ", " << jsonSafe(image->uvMin.y, "UIImage")', 'the UV maximum is written from the minimum')
m('s3-codec-size-swapped', CODEC, '"  \\"Size\\": [" << jsonSafe(image->size.x, "UIImage") << ", " << jsonSafe(image->size.y, "UIImage")', '"  \\"Size\\": [" << jsonSafe(image->size.y, "UIImage") << ", " << jsonSafe(image->size.x, "UIImage")', 'the size is written height first')
m('s3-codec-anchor-dropped', CODEC, '"  \\"Anchor\\": " << static_cast<int>(image->anchor) << ",\\n";\n        out << indent << "  \\"Offset\\": [" << jsonSafe(image->offset.x, "UIImage")', '"  \\"Anchor\\": " << 0 << ",\\n";\n        out << indent << "  \\"Offset\\": [" << jsonSafe(image->offset.x, "UIImage")', 'the anchor is written as the default')
m('s3-read-visible-default-false', CODEC, 'image.visible = im["Visible"].AsBool(true);', 'image.visible = im["Visible"].AsBool(false);', 'an absent Visible reads hidden')
m('s3-read-visible-ignored', CODEC, 'image.visible = im["Visible"].AsBool(true);', 'image.visible = true;', 'Visible is not read')
m('s3-read-border-right-wrong-index', CODEC, 'image.border.right = border[2].AsFloat(0.0f);', 'image.border.right = border[3].AsFloat(0.0f);', 'the right border is read from the bottom\'s slot')
m('s3-read-border-length-inverted', CODEC, 'if (border.size() == 4) {', 'if (border.size() != 4) {', 'a four-number border is refused')
m('s3-read-texturesize-default', CODEC, 'image.textureSize = readVec2(im["TextureSize"], glm::vec2(0.0f));', 'image.textureSize = readVec2(im["TextureSize"], glm::vec2(1.0f));', 'an absent TextureSize reads as 1x1 and no longer asks the store for the file\'s size')
m('s3-read-path-ignores-guid', CODEC, 'image.path = readAssetRef(im, "Path");', 'image.path = im["Path"].AsString("");', 'the path is read without following the file\'s identity')
m('s3-read-corner-default', CODEC, 'image.cornerRadius = im["CornerRadius"].AsFloat(0.0f);', 'image.cornerRadius = im["CornerRadius"].AsFloat(8.0f);', 'an absent CornerRadius reads as 8')
m('s3-read-tint-ignored', CODEC, 'image.tint = readVec4(im["Tint"], image.tint);', '', 'the tint is not read')
m('s3-read-offset-ignored', CODEC, 'image.offset = readVec2(im["Offset"], image.offset);', '', 'the offset is not read')
m('s3-read-uv-ignored', CODEC, 'image.uvMax = readVec2(im["UvMax"], image.uvMax);', '', 'the UV maximum is not read')

# ---- RepointAssets
m('s3-repoint-not-counted', AR, 'if (repoint(registry.get<UIImageComponent>(entity).path, move)) {\n                ++result.componentFields;', 'if (repoint(registry.get<UIImageComponent>(entity).path, move)) {\n                (void)result;', 'an image path is moved and not counted')
m('s3-repoint-never', AR, 'if (repoint(registry.get<UIImageComponent>(entity).path, move)) {', 'if (false && repoint(registry.get<UIImageComponent>(entity).path, move)) {', 'an image path is never moved with its file')

# ---- UIImageStore (the device suite)
m('s3-store-no-normalise', ST, 'const std::string key = AssetDatabase::NormalisePath(path);', 'const std::string key = path;', 'two spellings of one path are two images', GP)
m('s3-store-failures-not-cached', ST, 'm_paths.emplace(key, answer);\n    return answer;', 'if (answer.handle != 0) m_paths.emplace(key, answer);\n    return answer;', 'an unreadable file is decoded again at every ask', GP)
m('s3-store-no-cache', ST, 'if (const auto it = m_paths.find(key); it != m_paths.end()) return it->second;', 'if (const auto it = m_paths.find(key); it != m_paths.end() && false) return it->second;', 'a path read twice makes two images', GP)
m('s3-store-nearest-dropped', ST, 'answer = PathImage{handle, decoded.width, decoded.height, decoded.nearest};', 'answer = PathImage{handle, decoded.width, decoded.height, false};', 'the answer never says Nearest', GP)
m('s3-store-always-nearest', ST, 'answer = PathImage{handle, decoded.width, decoded.height, decoded.nearest};', 'answer = PathImage{handle, decoded.width, decoded.height, true};', 'every answer says Nearest', GP)
m('s3-resolver-drops-nearest', ST, 'return UIImageInfo{image.handle, glm::vec2(static_cast<float>(image.width), static_cast<float>(image.height)), image.nearest};', 'return UIImageInfo{image.handle, glm::vec2(static_cast<float>(image.width), static_cast<float>(image.height)), false};', 'the resolver the app publishes does not pass the filter on', GP)
m('s3-resolver-size-swapped', ST, 'glm::vec2(static_cast<float>(image.width), static_cast<float>(image.height)), image.nearest};', 'glm::vec2(static_cast<float>(image.height), static_cast<float>(image.width)), image.nearest};', 'the resolver answers height by width', GP)
m('s3-store-no-fit-check', ST, 'if (!TextureRegistry::FitsTheDevice(decoded.width, decoded.height, maxDimension)) {', 'if (false) {', 'an image larger than the device can make is attempted', GP)
m('s3-store-sizeof-swapped', ST, 'return glm::vec2(static_cast<float>(image.width), static_cast<float>(image.height));', 'return glm::vec2(static_cast<float>(image.height), static_cast<float>(image.width));', 'SizeOf answers height by width', GP)
m('s3-store-invalidate-keeps-failure', ST, 'm_paths.erase(it);\n    if (handle != 0) Destroy(handle);', 'if (handle != 0) Destroy(handle);', 'Invalidate does not forget a path that failed', GP)
m('s3-store-invalidate-no-destroy', ST, 'if (handle != 0) Destroy(handle);   // deferred on the device', 'if (false) Destroy(handle);   // deferred on the device', 'Invalidate forgets the path and leaks the image', GP)
m('s3-store-invalidate-unnormalised', ST, 'const auto it = m_paths.find(AssetDatabase::NormalisePath(path));\n    if (it == m_paths.end()) return false;', 'const auto it = m_paths.find(path);\n    if (it == m_paths.end()) return false;', 'Invalidate does not normalise its argument', GP)
m('s3-store-invalidate-says-true', ST, 'if (it == m_paths.end()) return false;', 'if (it == m_paths.end()) return true;', 'Invalidate says it forgot a path it never had (the watcher would reload for nothing)', GP)
m('s3-store-haspath-unnormalised', ST, 'return m_paths.find(AssetDatabase::NormalisePath(path)) != m_paths.end();', 'return m_paths.find(path) != m_paths.end();', 'HasPath does not normalise', GP)
m('s3-store-destroy-keeps-paths', ST, 'path = path->second.handle == handle ? m_paths.erase(path) : std::next(path);', 'path = std::next(path);', 'Destroy leaves a path answering with a handle that is gone', GP)
m('s3-store-destroy-erases-all-paths', ST, 'path = path->second.handle == handle ? m_paths.erase(path) : std::next(path);', 'path = m_paths.erase(path);', 'Destroy forgets every path, not those of the handle', GP)
