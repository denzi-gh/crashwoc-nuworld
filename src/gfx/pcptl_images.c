/* The particle effects' own images (PTL 18, gfx/pcptl.h): the game's thread adds them as it reads a mode pc file, the
   render thread reads them to make their GL textures (gfx/pcptl.c). Kept for the process's life: an id stays valid. */
#include "gfx/pcptl.h"

#include <SDL3/SDL.h>

typedef struct Image {
    uint8_t *rgba;
    int w, h;
} Image;

static struct {
    SDL_SpinLock lock;
    Image *items;
    uint32_t count, capacity;
} images;

uint32_t nw_pcptl_texture_add(const void *rgba, int w, int h)
{
    if (!rgba || w < 1 || h < 1 || w > 4096 || h > 4096) {
        return 0;
    }
    uint8_t *copy = SDL_malloc((size_t)w * (size_t)h * 4);
    if (!copy) {
        return 0;
    }
    SDL_memcpy(copy, rgba, (size_t)w * (size_t)h * 4);
    uint32_t id = 0;
    SDL_LockSpinlock(&images.lock);
    if (images.count == images.capacity) {
        uint32_t capacity = images.capacity ? images.capacity * 2 : 8;
        Image *items = SDL_realloc(images.items, capacity * sizeof(*items));
        if (items) {
            images.items = items;
            images.capacity = capacity;
        }
    }
    if (images.count < images.capacity) {
        images.items[images.count] = (Image){ copy, w, h };
        id = ++images.count;
    }
    SDL_UnlockSpinlock(&images.lock);
    if (!id) {
        SDL_free(copy);
    }
    return id;
}

bool nw_pcptl_image(uint32_t id, const uint8_t **rgba, int *w, int *h)
{
    SDL_LockSpinlock(&images.lock);
    Image image = id >= 1 && id <= images.count ? images.items[id - 1] : (Image){ 0 };
    SDL_UnlockSpinlock(&images.lock);
    *rgba = image.rgba;
    *w = image.w;
    *h = image.h;
    return image.rgba != NULL;
}
