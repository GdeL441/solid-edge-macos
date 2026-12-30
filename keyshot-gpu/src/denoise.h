/* between the library and its denoiser helper. The shared memory holds four pictures of w * h * 16 bytes: colour, albedo, normals
 * (3 floats, close together), result; its last DN_CONTROL bytes hold struct dn_control */
#define DN_CONTROL 16384

/* progress in thousandths, from the helper; cancel, to the helper */
struct dn_control
{
    volatile int32_t progress, cancel;
};

struct dn_request
{
    uint32_t w, h, albedo, normal, quality, clean;
};

enum
{
    DN_FAILED = 1,
    DN_CANCELLED = 6
};

struct dn_reply
{
    uint32_t error;
    float ms;
    char text[248];
};
