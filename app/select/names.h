#ifndef ZSV_SELECT_NAMES_H
#define ZSV_SELECT_NAMES_H

// Column name lookup, shared by select and select-pull

#include <stdlib.h>
#include <string.h>
#include <zsv/utils/string.h>

// zsv_select_name_key(): name as a map key: two names have the same key if and only if zsv_stricmp() finds them equal.
// Returns NULL if out of memory; caller must free()
static char *zsv_select_name_key(const unsigned char *name) {
  size_t len = strlen((const char *)name);
  return (char *)zsv_strtolowercase(name, &len);
}

// the first `indexed` input columns, by name; each value is a 1-based column index
struct zsv_select_input_names {
  struct zsv_strmap *map;
  unsigned int indexed;
};

// zsv_select_find_input(): set *found to the 1-based index of the first column with the given name, or to 0 if there
// is none. A blank name matches only a blank name. Returns 0, or 1 if out of memory
static int zsv_select_find_input(struct zsv_select_input_names *x, unsigned char *const *header_names,
                                 unsigned int count, const unsigned char *name, unsigned int *found) {
  *found = 0;
  if (!(name && *name)) {
    for (unsigned int i = 0; i < count && !*found; i++)
      if (!(header_names[i] && *header_names[i]))
        *found = i + 1;
    return 0;
  }

  char *key = zsv_select_name_key(name);
  int err = !key;
  size_t *value = NULL;
  while (!err && !(value = zsv_strmap_find(x->map, key)) && x->indexed < count) {
    const unsigned char *header_name = header_names[x->indexed++];
    if (header_name && *header_name) {
      char *header_key = zsv_select_name_key(header_name);
      err = !header_key || (!zsv_strmap_find(x->map, header_key) && zsv_strmap_add(&x->map, header_key, x->indexed));
      free(header_key);
    }
  }
  if (value)
    *found = (unsigned int)*value;
  free(key);
  return err;
}

#endif
