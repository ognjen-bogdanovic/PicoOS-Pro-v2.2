#ifndef MENU_PHOTO_H
#define MENU_PHOTO_H
/* Built-in photo wallpaper (El Capitan, Yosemite).  See menu_photo.c. */
int photo_wall_ncolors(void);
const unsigned char *photo_wall_colors(void);   /* ncolors * RGB */
int photo_wall_slot(int i);                      /* palette slot of colour i */
/* Render the photo, cover-scaled, into dst (w*h palette indices) using the
 * 768-byte palette pal, whose photo slots must already hold the colours. */
int photo_wall_render(unsigned char *dst, int w, int h, const unsigned char *pal);
/* A small preview for the wallpaper gallery.  photo_slots_loaded=0 keeps to
 * colours that do not depend on the photo palette. */
int photo_wall_thumb(unsigned char *dst, int w, int h, const unsigned char *pal, int photo_slots_loaded);
/* true colour (0x00RRGGBB per pixel) versions */
int photo_wall_render32(unsigned *dst, int w, int h);
int photo_wall_thumb32(unsigned *dst, int w, int h);
#endif
