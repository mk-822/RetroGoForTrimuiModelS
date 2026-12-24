"""Adapt the upstream SDL1 backend for the fixed Model S framebuffer."""
from pathlib import Path

p = Path("src/platform/sdl/sdl_ui.cpp")
s = p.read_text()
a = s.index("bool SdlUi::RequestVideoMode(")
b = s.index("void SdlUi::BeginDisplayModeChange()", a)
s = s[:a] + """bool SdlUi::RequestVideoMode(int width, int height, bool) {
    // The only mode can be element zero in SDL_ListModes.
    current_display_mode.width = width;
    current_display_mode.height = height;
    current_display_mode.bpp = 16;
    current_display_mode.flags = SDL_SWSURFACE;
    current_display_mode.zoom = 1;
    zoom_available = false;
    return width == 320 && height == 240;
}

""" + s[b:]
s = s.replace("case SDL_KEYDOWN:", """case SDL_KEYDOWN:
            if (evnt.key.keysym.sym == SDLK_ESCAPE) {
                Player::exit_flag = true;
                return;
            }""", 1)
s = s.replace("SDL_UpdateRect(sdl_surface, 0, 0, 0, 0);", """SDL_UpdateRect(sdl_surface, 0, 0, 0, 0);
    static bool shown = false;
    if (!shown) { fprintf(stderr, "Model S: first frame displayed\\n"); shown = true; }""")
s = s.replace("if (!sdl_surface)\n", """if (sdl_surface) fprintf(stderr, "Model S: %dx%d %d bpp\\n",
        sdl_surface->w, sdl_surface->h, sdl_surface->format->BitsPerPixel);
    if (!sdl_surface)
""", 1)
p.write_text(s)
