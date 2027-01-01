#pragma once

#include <cstdint>
#include <memory>
#include <vector>

class DmaBuffer;

// A picture ready to upload: premultiplied RGBA. Square unless `height` is set. A window picture
// can instead live in a GPU buffer (`dma`), with no pixels here.
struct Image {
    std::uint64_t id = 0;  // unique, for caching
    // The same id with a newer version is the same picture changed (a live window): the
    // renderer replaces what it holds instead of making a new texture.
    std::uint64_t version = 0;
    int size = 0;          // width in pixels, and the height of a square one
    int height = 0;        // 0 for a square picture
    std::vector<unsigned char> pixels;
    std::shared_ptr<const DmaBuffer> dma;  // the picture is this buffer, not `pixels`
    bool flipped = false;                  // rows run bottom to top (only for `dma`)
};

// A number no other picture has.
std::uint64_t newImageId();

// The same for a GPU buffer, far from those, and the buffers that are gone: a renderer frees the textures it made of them
// (a texture keeps the GPU memory alive). Each has a running number; deadBuffersSince() gives the ids with a number from
// `since` on, and `since` becomes the number to ask from next time.
std::uint64_t newBufferId();
void buryBuffer(std::uint64_t id);
std::vector<std::uint64_t> deadBuffersSince(std::uint64_t& since);
