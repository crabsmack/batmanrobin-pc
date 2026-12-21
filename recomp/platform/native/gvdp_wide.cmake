# The native runner's copy of the engine's genesis_vdp.c with gvdp_wide.h's hooks (see that header). Each
# replacement must match the pinned engine's text exactly once, or the configure stops.
set(GVDP_WIDE_SRC "${RUNNER_ROOT}/video/genesis_vdp.c")
set(GVDP_WIDE_C "${CMAKE_BINARY_DIR}/gvdp_wide/genesis_vdp_wide.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GVDP_WIDE_SRC}")
file(READ "${GVDP_WIDE_SRC}" GVDP_WIDE_TEXT)
string(REPLACE "\r\n" "\n" GVDP_WIDE_TEXT "${GVDP_WIDE_TEXT}")

function(gvdp_wide_replace FROM TO)
    string(FIND "${GVDP_WIDE_TEXT}" "${FROM}" AT)
    string(FIND "${GVDP_WIDE_TEXT}" "${FROM}" LAST REVERSE)
    if(AT EQUAL -1 OR NOT AT EQUAL LAST)
        message(FATAL_ERROR "gvdp_wide.cmake: the engine's genesis_vdp.c changed: not found exactly once:\n${FROM}")
    endif()
    string(REPLACE "${FROM}" "${TO}" OUT "${GVDP_WIDE_TEXT}")
    set(GVDP_WIDE_TEXT "${OUT}" PARENT_SCOPE)
endfunction()

gvdp_wide_replace("#include \"genesis_vdp.h\""
    "#include \"video/genesis_vdp.h\"\n#define GVDP_WIDE_IMPL 1\n#include \"gvdp_wide.h\"\n/* the plane hook needs the line's planes fetched whole (the same pixels as SCALAR) */\n#undef GENESIS_BATCHED_PLANES\n#define GENESIS_BATCHED_PLANES 1")
gvdp_wide_replace("vram_read_word(v, (uint16_t)(e + 6)) & 0x3FF" "wide_xword(vram_read_word(v, (uint16_t)(e + 6)))")
gvdp_wide_replace("s->x & 0x3FF, 1, &cut" "wide_xword(s->x), 1, &cut")
gvdp_wide_replace("if (xword & 0x1FF) L->spr_ovr = 1;" "if (!wide_masks(xword)) L->spr_ovr = 1;")
gvdp_wide_replace("#else\n    PlanePixelCache cache_a = { ~0u, 0 };"
    "    if (s_wide_plane_hook) s_wide_plane_hook(v, line, total, offset, plane_a, plane_b);\n#else\n    PlanePixelCache cache_a = { ~0u, 0 };")

file(CONFIGURE OUTPUT "${GVDP_WIDE_C}" CONTENT "@GVDP_WIDE_TEXT@" @ONLY)
