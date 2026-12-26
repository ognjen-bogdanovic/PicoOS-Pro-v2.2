#ifndef BROWSER_DOM_H
#define BROWSER_DOM_H

#include <stddef.h>

typedef struct dom_doc dom_doc;
typedef struct dom_node dom_node;
typedef struct dom_attr dom_attr;

struct dom_attr {
    char *name, *value;
    dom_attr *next;
};

struct dom_node {
    dom_doc *doc;
    int type;                       /* 0 text, 1 element, 2 document */
    char *tag;                      /* lower-case element name */
    char *text;                     /* decoded text, or raw script/style text */
    dom_attr *attrs;
    dom_node *parent, *first, *last, *next;
    dom_node *all_next;             /* document owns every node, even detached ones */
    unsigned executed : 1;
    unsigned raw_text : 1;
};

struct dom_doc {
    dom_node *root;
    dom_node *body;
    dom_node *title;
    dom_node *all;
    unsigned dirty;
    unsigned mutations;
};

dom_doc *dom_parse(const char *html, size_t len);
void dom_free(dom_doc *doc);
dom_node *dom_new_element(dom_doc *doc, const char *tag);
dom_node *dom_new_text(dom_doc *doc, const char *text);
void dom_append(dom_node *parent, dom_node *child);
void dom_remove(dom_node *node);
void dom_clear(dom_node *node);

const char *dom_attr_get(dom_node *node, const char *name);
void dom_attr_set(dom_node *node, const char *name, const char *value);
void dom_attr_remove(dom_node *node, const char *name);

dom_node *dom_find_id(dom_node *root, const char *id);
dom_node *dom_query(dom_node *root, const char *selector);
dom_node *dom_find_tag(dom_node *root, const char *tag);
int dom_tag_is(dom_node *node, const char *tag);

char *dom_text_content(dom_node *node);
void dom_set_text(dom_node *node, const char *text);
char *dom_inner_html(dom_node *node);
int dom_set_html(dom_node *node, const char *html);
char *dom_serialize(dom_doc *doc, size_t *len_out);

#endif
