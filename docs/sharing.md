# Share from the phone to your device

People can send a link, a text or a picture to your device from the share menu of any iPhone app: a place from Maps to a bike computer, a song to a player, a photo to a keychain. They tap Share, then PocketNIC, then your device.

It also works while the PocketNIC app is closed.

## Say what your device takes

Add `.share` to the card from [Settings in the app](settings.md):

```c
static const pocketnic_card_t card = {
    .name = "Compass", .kind = "display",
    .share = {
        .links = "maps.app.goo.gl|maps.apple.com|maps.apple|google.com/maps",
        .on_share = on_share,
    },
};
```

| Field | What it is |
|---|---|
| `links` | which links, separated by a vertical bar. `"*"` takes all, `NULL` none |
| `text` | `true` takes plain text |
| `image_width`, `image_height` | takes pictures. The phone shrinks them to fit into this size, usually your screen |
| `max_size` | the most your device takes at once, in bytes. Default: 2048, or 24576 with pictures |
| `on_share` | your function |

The phone shows your device only for things that it takes.

**Links:** `spotify.com` also covers `open.spotify.com`. `google.com/maps` covers everything that starts with it, but not `google.com/search`.

## Use it

```c
static void on_share(const pocketnic_shared_t *shared)
{
    if (shared->link) {
        open_link(shared->link, shared->text);  // the text may be NULL
    } else if (shared->image) {
        show_jpeg(shared->image, shared->image_size, shared->image_width, shared->image_height);
    } else {
        show_text(shared->text);
    }
}
```

- You get the link as the other app shares it. Short links, such as those of Google Maps, lead to the real address with an HTTP request.
- Pictures are ordinary JPEG files. The phone makes a new one, without the place and time of the photo.
- Everything in `shared` is gone when `on_share` returns. Copy what you want to keep.
- `on_share` has a task of its own. It may take its time and use the network, for example to open the link.
- PocketNIC takes memory for `max_size` bytes at most, from the first byte until `on_share` returns. If something else arrives meanwhile, it needs the same again.
- The task has 8 KB of stack. Change it with `CONFIG_POCKETNIC_CALLBACK_STACK`.

## Show pictures with LVGL

Turn on its JPEG decoder:

```
CONFIG_LV_USE_TJPGD=y
CONFIG_LV_USE_FS_MEMFS=y
CONFIG_LV_FS_MEMFS_LETTER=77
```

Some chips, such as the ESP32-C6, have an older decoder with the same names in their ROM, and the screen stays black. These lines at the end of your project's `CMakeLists.txt` keep the two apart:

```cmake
idf_component_get_property(lvgl lvgl__lvgl COMPONENT_LIB)
target_compile_definitions(${lvgl} PRIVATE jd_prepare=lv_jd_prepare jd_decomp=lv_jd_decomp)
```

A complete program is in [`desk_friend`](../firmware/examples/desk_friend).
