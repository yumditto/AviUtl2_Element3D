#include "height_images.hpp"

#include <string>
#include <utility>

#include "common.hpp"
#include "texture_cache.hpp"

namespace scene3d::plugin {

namespace {

class CachedHeightImages final : public HeightImageSource {
public:
    std::shared_ptr<const HeightImage> open(const AssetPath& file, const std::string& project_file, int channel, bool invert,
                                            int max_size) override {
        text3d::win::TextureRequest request;
        request.color = false;
        request.image = file.image;
        for (const std::string& c : asset_candidates(file, project_file)) request.paths.push_back(from_utf8(c));
        const std::shared_ptr<const text3d::win::HeightPixels> px = text3d::win::load_height_pixels(request, channel, invert, max_size);
        if (!px) return nullptr;
        auto image = std::make_shared<HeightImage>();
        image->width = px->width;
        image->height = px->height;
        image->values = std::shared_ptr<const std::vector<float>>(px, &px->values);
        image->range = px->range;
        image->key = "h" + std::to_string(px->id);
        return image;
    }
};

}  // namespace

HeightImageSource& height_images() {
    static CachedHeightImages source;
    return source;
}

}  // namespace scene3d::plugin
