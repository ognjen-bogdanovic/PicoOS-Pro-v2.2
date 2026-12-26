#include <stdio.h>
#include <string.h>
#include "../../kernel/hda_digital.h"

static void require(int condition, const char *message)
{
    if (!condition) { fprintf(stderr, "FAIL: %s\n", message); _Exit(1); }
}
static void expect(const unsigned char *got, const unsigned char *want, const char *what)
{
    if (memcmp(got, want, HDA_AUDIO_INFOFRAME_BYTES)) {
        fprintf(stderr, "FAIL: %s\n got:", what);
        for (int i = 0; i < HDA_AUDIO_INFOFRAME_BYTES; i++) fprintf(stderr, " %02x", got[i]);
        fprintf(stderr, "\nwant:");
        for (int i = 0; i < HDA_AUDIO_INFOFRAME_BYTES; i++) fprintf(stderr, " %02x", want[i]);
        fprintf(stderr, "\n");
        _Exit(1);
    }
}

int main(void)
{
    unsigned char frame[HDA_AUDIO_INFOFRAME_BYTES];
    static const unsigned char hdmi[9]  = {0x84,0x01,0x0a,0x70,0x01,0,0,0,0};
    static const unsigned char nvdp[9]  = {0x84,0x1b,0x44,0x1c,0x01,0,0,0,0};
    static const unsigned char dp[9]    = {0x84,0x1b,0x44,0x01,0,0,0,0,0};
    require(HDA_ELD_FIXED_BYTES == 20, "ELD monitor name starts at the baseline offset 20");
    require(hda_digital_infoframe(frame, 0, 0, 2), "HDMI frame generation");
    expect(frame, hdmi, "HDMI stereo Audio InfoFrame and checksum");
    require(hda_digital_infoframe(frame, 0, 1, 2), "NVIDIA HDMI generation");
    expect(frame, hdmi, "NVIDIA workaround must not alter ordinary HDMI");
    require(hda_digital_infoframe(frame, 1, 1, 2), "NVIDIA DP generation");
    expect(frame, nvdp, "NVIDIA DP HDMI-style placement and checksum");
    require(hda_digital_infoframe(frame, 1, 0, 2), "ordinary DP generation");
    expect(frame, dp, "ordinary DP layout without checksum displacement");
    require(!hda_digital_infoframe(frame, 2, 1, 2), "reserved connection rejected");
    require(!hda_digital_infoframe(frame, 0, 0, 1), "invalid channel count rejected");

    require(!hda_digital_pin_supported(0, HDA_PINCAP_HDMI | HDA_PINCAP_DP), "analogue pin receives no DIP");
    require(!hda_digital_pin_supported(1u << 9, 0), "non-HDMI digital pin receives no DIP");
    require(hda_digital_pin_supported(1u << 9, HDA_PINCAP_HDMI), "HDMI pin accepted");
    require(hda_digital_pin_supported(1u << 9, HDA_PINCAP_DP), "DP pin accepted");
    require(hda_digital_connection(1, 0, HDA_PINCAP_DP) == 0, "valid ELD overrides dual-mode pin caps");
    require(hda_digital_connection(1, 1, HDA_PINCAP_HDMI) == 1, "valid DP ELD is authoritative");
    require(hda_digital_connection(0, 0, HDA_PINCAP_DP) == 1, "missing ELD uses DP capability fallback");
    require(hda_digital_connection(0, 0, HDA_PINCAP_HDMI) == 0, "missing ELD uses HDMI capability fallback");
    require(hda_digital_output_variants(0, HDA_PINCAP_HDMI | HDA_PINCAP_DP) == 2,
            "ambiguous dual-mode pin exposes graphical HDMI and DP alternatives");
    require(hda_digital_output_variants(1, HDA_PINCAP_HDMI | HDA_PINCAP_DP) == 1,
            "valid ELD suppresses duplicate manual alternatives");
    require(hda_digital_output_variants(0, HDA_PINCAP_HDMI) == 1 &&
            hda_digital_output_variants(0, HDA_PINCAP_DP) == 1,
            "single-mode pins never acquire invented alternatives");

    require(hda_rirb_solicited(0, 0), "ordinary codec-zero response accepted");
    require(hda_rirb_solicited(3, 3), "matching solicited codec response accepted");
    require(!hda_rirb_solicited(0x10, 0), "unsolicited ELD/presence response rejected");
    require(!hda_rirb_solicited(2, 3), "response from another codec rejected");
    require(!hda_rirb_solicited(0, -1) && !hda_rirb_solicited(0, 15),
            "invalid codec addresses rejected");

    /* NVIDIA-style short ELD: a valid 32-byte object with a 12-byte name.
     * The former offset-84 parser rejected this and fell back to DP even when
     * the actual ELD connection was HDMI. */
    unsigned char eld[128] = {0};
    int connection = -1; char name[24] = "unchanged";
    eld[0] = 2 << 3; eld[2] = 7; eld[4] = (3 << 5) | 12; eld[5] = (1 << 4) | (1 << 2);
    memcpy(eld + HDA_ELD_FIXED_BYTES, "GTX MONITOR\n", 12);
    require(hda_digital_parse_eld(eld, 32, &connection, name, sizeof name), "valid short DP ELD");
    require(connection == 1 && !strcmp(name, "GTX MONITOR"),
            "ELD offset-20 connection and newline/space-trimmed monitor name");
    eld[5] = (1 << 4); connection = -1;
    require(hda_digital_parse_eld(eld, 32, &connection, name, sizeof name) && connection == 0,
            "short HDMI ELD remains authoritative on a dual-mode NVIDIA pin");

    /* Real-world basic-audio layout: no monitor name, one SAD, 24 bytes. */
    unsigned char basic[24] = {0x10,0x00,0x05,0x00,0x00,0x10,0x00,0x01};
    basic[20] = 0x09; basic[21] = 0x07; basic[22] = 0x01;
    connection = -1; name[0] = 'x'; name[1] = 0;
    require(hda_digital_parse_eld(basic, (int)sizeof basic, &connection, name, sizeof name),
            "24-byte basic-audio ELD accepted");
    require(connection == 0 && name[0] == 0, "empty monitor name and HDMI connection parsed");

    eld[0] = 7 << 3;
    require(!hda_digital_parse_eld(eld, 32, &connection, name, sizeof name), "unknown ELD version rejected");
    eld[0] = 2 << 3; eld[5] = 3 << 2;
    require(!hda_digital_parse_eld(eld, 32, &connection, name, sizeof name), "reserved ELD connection rejected");
    eld[5] = 0; eld[4] = 17;
    require(!hda_digital_parse_eld(eld, 128, &connection, name, sizeof name), "oversized monitor name rejected");
    eld[4] = 12;
    require(!hda_digital_parse_eld(eld, 31, &connection, name, sizeof name), "truncated monitor name rejected");
    require(!hda_digital_parse_eld(eld, 19, &connection, name, sizeof name), "short baseline rejected");
    puts("PASS: HDA NVIDIA ELD offset/short objects, manual dual-mode choice, RIRB filtering and HDMI/DP infoframes");
    return 0;
}
