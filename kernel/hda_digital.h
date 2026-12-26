/* Pure HDA HDMI/DisplayPort packet, response and ELD helpers.
 * Kept independent of MMIO so the exact byte contracts can be host-tested.
 * The layouts and verb sequence mirror Linux sound/hda/codecs/hdmi. */
#ifndef PICO_HDA_DIGITAL_H
#define PICO_HDA_DIGITAL_H

#define HDA_AUDIO_INFOFRAME_BYTES 9
#define HDA_ELD_FIXED_BYTES 20       /* header/baseline fields before monitor name */
#define HDA_ELD_MAX_NAME 16
#define HDA_PINCAP_HDMI (1u << 7)
#define HDA_PINCAP_DP (1u << 24)

static int hda_digital_pin_supported(unsigned widget_caps, unsigned pin_caps)
{
    return !!(widget_caps & (1u << 9)) && !!(pin_caps & (HDA_PINCAP_HDMI | HDA_PINCAP_DP));
}

static int hda_digital_connection(int eld_valid, int eld_connection, unsigned pin_caps)
{
    if (eld_valid) return eld_connection == 1 ? 1 : 0;
    return !!(pin_caps & HDA_PINCAP_DP); /* conservative capability fallback */
}

/* A dual-mode pin with no valid ELD is ambiguous.  Expose both real modes so
 * the graphical output list can select HDMI or DP instead of blindly keeping
 * the DP-capability fallback.  Valid ELD always remains authoritative. */
static int hda_digital_output_variants(int eld_valid, unsigned pin_caps)
{
    return !eld_valid && (pin_caps & (HDA_PINCAP_HDMI | HDA_PINCAP_DP)) ==
           (HDA_PINCAP_HDMI | HDA_PINCAP_DP) ? 2 : 1;
}

/* RIRB response-ex: low nibble is codec address, bit 4 marks an unsolicited
 * response.  Asynchronous NVIDIA ELD/presence notifications must never be
 * mistaken for the answer to the verb just submitted. */
static int hda_rirb_solicited(unsigned response_ex, int codec)
{
    return codec >= 0 && codec < 15 && !(response_ex & (1u << 4)) &&
           (response_ex & 15u) == (unsigned)codec;
}

/* connection: 0 = HDMI, 1 = DisplayPort.  Nvidia DP uses the HDMI-style
 * packet placement with DP version/length values, including its checksum.
 * Ordinary DP has no checksum byte: byte 3 is already CC02_CT47. */
static int hda_digital_infoframe(unsigned char *out, int connection,
                                 int nvidia, int channels)
{
    if (!out || (connection != 0 && connection != 1) || channels < 2 || channels > 8)
        return 0;
    for (int i = 0; i < HDA_AUDIO_INFOFRAME_BYTES; i++) out[i] = 0;
    if (connection == 0 || nvidia) {
        unsigned sum = 0;
        out[0] = 0x84;
        out[1] = connection ? 0x1b : 0x01;
        out[2] = connection ? 0x44 : 0x0a;
        out[4] = (unsigned char)(channels - 1); /* stereo CA=0: FL/FR */
        for (int i = 0; i < HDA_AUDIO_INFOFRAME_BYTES; i++) sum += out[i];
        out[3] = (unsigned char)(0u - sum);
    } else {
        out[0] = 0x84;
        out[1] = 0x1b;
        out[2] = 0x44;
        out[3] = (unsigned char)(channels - 1);
    }
    return 1;
}

/* Parse only the bounded baseline fields PicoOS uses.  The raw ELD starts
 * with its header; connection type is byte 5 bits 3:2, monitor-name length is
 * byte 4 bits 4:0 and the name itself starts at byte 20 (not byte 84). */
static int hda_digital_parse_eld(const unsigned char *eld, int size,
                                 int *connection, char *name, int name_max)
{
    if (name && name_max > 0) name[0] = 0;
    if (!eld || !connection || size < HDA_ELD_FIXED_BYTES) return 0;
    int version = (eld[0] >> 3) & 31;
    int conn = (eld[5] >> 2) & 3;
    int length = eld[4] & 31;
    if ((version != 2 && version != 31) || conn > 1 ||
        length > HDA_ELD_MAX_NAME || HDA_ELD_FIXED_BYTES + length > size)
        return 0;
    *connection = conn;
    if (name && name_max > 0) {
        if (length > name_max - 1) length = name_max - 1;
        for (int i = 0; i < length; i++) {
            unsigned char c = eld[HDA_ELD_FIXED_BYTES + i];
            name[i] = (char)(c >= 32 && c <= 126 ? c : ' ');
        }
        while (length > 0 && name[length - 1] == ' ') length--;
        name[length] = 0;
    }
    return 1;
}

#endif
