#!/usr/bin/env python3
"""A one-texel-per-pixel copy (psx_uv_tri_pixel_copy) must not reach the
texture filter: a screen faded by drawing it over itself would smear. Checked
in the source, as no Vulkan device is needed; test_gl_blend_accuracy.c and
test_sw_pixel_copy.c draw the same scene on the other two backends."""
from pathlib import Path
import re

root = Path(__file__).parents[1]
source = (root / "src" / "gpu_vk_renderer.c").read_text()
draw = re.search(r"static void gpu_textured_triangle\(.*?\n\}", source, flags=re.DOTALL)
assert draw, "gpu_textured_triangle not found"
body = draw.group(0)
assert body.index("psx_uv_tri_pixel_copy(") < body.index("psx_uv_tri_center_sample("), (
    "the copy test must see the original texture coordinates"
)
assert "filter != s_tb_filter" in body and "s_tb_filter = filter;" in body, (
    "the copy must be part of the batch key"
)
assert "s_tb_filter = s_texfilter" not in body

shader = (root / "shaders" / "geo_tex.frag").read_text()
assert 0 <= shader.find("(pc.u_filter & 32) != 0") < shader.find("pc.u_filter == 0"), (
    "the copy must be decided before the filter modes"
)
print("Vulkan pixel copy test passed")
