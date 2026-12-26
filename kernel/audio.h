/* Internal PCM drivers behind the stable kernel/app audio interface. */
#ifndef PICO_KERNEL_AUDIO_H
#define PICO_KERNEL_AUDIO_H

int hda_init(void);                    /* number of usable DAC -> pin outputs */
const char *hda_output_name(int index);
void hda_refresh_output(int index);  /* re-read graphics-supplied ELD while idle */
int hda_output_connected(int index); /* analogue, or digital with confirmed ELD */
int hda_output_vendor(int index);    /* PCI vendor of the controller (0x10de NVIDIA card) */
int hda_output_digital(int index);   /* HDMI/DisplayPort route */
const char *hda_output_monitor(int index); /* monitor name from the ELD, or "" */
int hda_output_total(void);
int hda_open(int index, int rate, int channels);
int hda_write(int index, const i16 *pcm, int frames);
int hda_buffered_ms(int index);
void hda_pause(int index, int paused);
void hda_close(int index);
void hda_set_volume(int percent);      /* effective software PCM gain */

#endif
