# Floor seam tolerance for the FIELD point-in-triangle test sub_00505850.
#
# 505850 decides whether a point lies on a floor triangle: for each edge it compares the atan2
# angle of the edge with the angle from the edge's end vertex to the point, wraps the difference
# into (-pi, pi], and rejects the point if the difference is below 0 (c.lt.s at 0x505a08, 0x505ac8,
# 0x505b88). A point that lies on the shared edge of two triangles gives a difference of about 0,
# and its sign then depends on the last bit of the float maths. With the PC's float results, a
# point 5e-8 left of a seam comes out slightly negative for both triangles, so no floor is found.
# This is what sends Yuri back to AZ when he enters the Graveyard: his first steps from (0, -84.1)
# land at x = -5.1e-8, on the x = 0 seam, and the object mover undoes every step.
#
# The patch lets a difference down to -1e-5 rad count as inside (a point at most about 1e-5 times
# its distance to the vertex outside the edge). PS2X_GY_SEAM=0 turns it off at run time.
HELPER = r'''
#include <cstdlib>
namespace {
float gy_seam_limit()
{
    static const float limit = [] {
        const char *v = std::getenv("PS2X_GY_SEAM");
        return (v && v[0] == '0' && v[1] == 0) ? 0.0f : -1.0e-5f;
    }();
    return limit;
}
}
'''


def patch(src: str) -> str:
    """Returns the source of zz_ovl_FIELD_sub_00505850_0x505850.cpp with the seam tolerance."""
    assert src.count('namespace shc_ovl_FIELD {\n') == 1
    src = src.replace('namespace shc_ovl_FIELD {\n', 'namespace shc_ovl_FIELD {\n' + HELPER, 1)
    for address in ('505a08', '505ac8', '505b88'):
        old = (f'    ctx->pc = 0x{address}u;\n'
               '    ctx->fcr31 = (FPU_C_OLT_S(ctx->f[2], ctx->f[0])) ?')
        new = (f'    ctx->pc = 0x{address}u;\n'
               '    ctx->fcr31 = (FPU_C_OLT_S(ctx->f[2], gy_seam_limit())) ?')
        assert src.count(old) == 1, address
        src = src.replace(old, new)
    return src
