idf_component_register(
    SRCS "main.c" "ui.c" "launcher.c" "weather_card.c" "gif_viewer.c" "settings.c"
         "net.c" "weather.c" "weather_parse.c" "wx_scene.c" "sys.c"
         "photo_frame.c" "photo_store.c" "photo_decode.c"
         "filedrop.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "filedrop.html"
    # HEIC decoder for the File drop page: heic-to 1.6.7 (dist/iife/heic-to.js, LGPL-3.0,
    # https://github.com/hoppergee/heic-to), stored gzipped and served as it is
    EMBED_FILES "heic-to.js.gz"
)

# The weather scene is drawn pixel by pixel 25 times a second
set_source_files_properties(wx_scene.c ui.c PROPERTIES COMPILE_OPTIONS "-O2")
