#ifndef BROWSER_SITES_H
#define BROWSER_SITES_H
#include "picoapp.h"

/* Return a real static endpoint for a DuckDuckGo query, or 0 when no rewrite
 * is needed. The original URL remains in history/the address field. */
int browser_site_rewrite(const char *url, char *out, u32 cap);

/* Convert real YouTube/DuckDuckGo response data into bounded semantic HTML.
 * 1 = transformed, 0 = not a handled page, -1 = malformed/unsupported data. */
int browser_site_transform(const char *url, const char *input, u32 input_len,
                           char *output, u32 output_cap, u32 *output_len,
                           int *result_count);

/* Video records ("PYT1" format, see browser_sites.c) from a bare YouTube
 * JSON response such as youtubei/v1/next. */
int browser_youtube_records(const char *input, u32 input_len, char *output, u32 output_cap,
                            u32 *output_len, int *result_count);

int browser_site_is_youtube(const char *url);
int browser_site_is_duckduckgo(const char *url);
int browser_site_is_bing(const char *url);
/* the words of a Google search URL (Google needs JavaScript), else 0 */
int browser_site_search_words(const char *url, char *out, u32 cap);

#endif
