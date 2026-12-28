#include "procedure.h"
#include "key-bindings.h"

#include <errno.h>
#include <stdio.h>
#include <assert.h>

#ifndef ZSVSHEET_CTRL
/* clang-format off */
#define ZSVSHEET_CTRL(c) ((c)&037)
/* clang-format on */
#endif

#define ZSVSHEET_KEY_ESC 27
#define ZSVSHEET_KEY_COPY ZSVSHEET_CTRL('c')  // copy the cell under the cursor (in edit mode, to sheet's own clipboard)
#define ZSVSHEET_KEY_PASTE ZSVSHEET_CTRL('v') // edit mode

#if 0
#define keyb_debug(...) fprintf(stderr, __VA_ARGS__)
#else
#define keyb_debug(...) ((void)0)
#endif

#define MAX_KEY_BINDINGS 512

static int prev_ch = -1;
static struct zsvsheet_key_binding key_bindings[MAX_KEY_BINDINGS] = {0};

zsvsheet_status zsvsheet_proc_key_binding_handler(struct zsvsheet_key_binding_context *ctx) {
  return zsvsheet_proc_invoke_from_keypress(ctx->binding->proc_id, ctx->ch, ctx->subcommand_context);
}

int zsvsheet_register_key_binding(struct zsvsheet_key_binding *binding) {
  if (binding->ch && zsvsheet_find_key_binding(binding->ch))
    return EEXIST; /* Key bound already */

  if (binding->proc_id != ZSVSHEET_PROC_INVALID && binding->handler == NULL)
    binding->handler = zsvsheet_proc_key_binding_handler;

  assert(binding->handler);

  for (int i = 0; i < MAX_KEY_BINDINGS; ++i) {
    if (key_bindings[i].taken == 0) {
      key_bindings[i] = *binding;
      key_bindings[i].taken = 1;
      return 0;
    }
  }

  return -ENOMEM;
}

int zsvsheet_register_proc_key_binding(char ch, zsvsheet_proc_id_t proc_id) {
  struct zsvsheet_key_binding binding = {
    .ch = ch,
    .proc_id = proc_id,
  };
  return zsvsheet_register_key_binding(&binding);
}

struct zsvsheet_key_binding *zsvsheet_get_key_binding(size_t i) {
  if (i >= MAX_KEY_BINDINGS)
    return NULL;

  if (key_bindings[i].ch != -1)
    return &key_bindings[i];

  return NULL;
}

struct zsvsheet_key_binding *zsvsheet_find_key_binding(int ch) {
  // ch 0 means "no key" -- both for unused (zeroed) slots and for command-only
  // procedures. Without this guard, Ctrl-Space (which getch() reports as 0) would
  // fire whichever such entry comes first.
  if (!ch)
    return NULL;
  for (int i = 0; i < MAX_KEY_BINDINGS; ++i) {
    if (key_bindings[i].ch == ch)
      return &key_bindings[i];
  }
  return NULL;
}

/* Subcommand context, that we later pass to procedures, seems a little out
 * of place here. Alternatively this function could only return the binding
 * and allow user to execute it.
 */
zsvsheet_status zsvsheet_key_press(int ch, void *subcommand_context) {
  int ret = zsvsheet_status_error;
  struct zsvsheet_key_binding *binding;
  struct zsvsheet_key_binding_context ctx;

  keyb_debug("key press %d prev %d\n", ch, prev_ch);

  binding = zsvsheet_find_key_binding(ch);
  if (!binding)
    goto not_found;

  ctx.ch = ch;
  ctx.prev_ch = prev_ch;
  ctx.binding = binding;
  ctx.subcommand_context = subcommand_context;
  ret = binding->handler(&ctx);
not_found:
  prev_ch = ch;
  return ret;
}

void zsvsheet_key_press_reset(void) {
  prev_ch = -1;
}

/*
 * Specific key bindings
 */

void zsvsheet_register_builtin_key_bindings(struct zsvsheet_key_binding *arr) {
  for (struct zsvsheet_key_binding *binding = arr; binding->ch != -1; ++binding)
    zsvsheet_register_key_binding(binding);
}

/*
 * VIM key bindings
 */

zsvsheet_status zsvsheet_vim_g_key_binding_dmux_handler(struct zsvsheet_key_binding_context *ctx) {
  /* Double g takes you to the top of the file in vim. We need to wait for the
   * second g in a row to execute the procedure */
  if (ctx->prev_ch == 'g') {
    if (ctx->ch == ctx->prev_ch)
      return zsvsheet_proc_invoke_from_keypress(zsvsheet_builtin_proc_move_top, ctx->ch, ctx->subcommand_context);
    else if (ctx->ch == '/')
      return zsvsheet_proc_invoke_from_keypress(zsvsheet_builtin_proc_sqlfilter, ctx->ch, ctx->subcommand_context);
  }
  return zsvsheet_status_ok;
}

/* clang-format off */
struct zsvsheet_key_binding zsvsheet_vim_key_bindings[] = {
  /* Quit is command-only, so it cannot be hit by accident. ch_name is what the help
     screen shows in its "Key(s)" column; it must stay in sync with the "q" alias on
     the quit row of builtin_procedures[] in sheet.c, which is what ':q' resolves through. */
  {
    .ch = '\0',
    .ch_name = ":q",
    .proc_id = zsvsheet_builtin_proc_quit,
  },

  { .ch = ZSVSHEET_KEY_ESC,    .proc_id = zsvsheet_builtin_proc_escape,        },
  {
    .ch = KEY_RESIZE,
    .proc_id = zsvsheet_builtin_proc_resize,
    .hidden = 1,
  },
  { .ch = '^',                 .proc_id = zsvsheet_builtin_proc_move_first_col,},
  { .ch = '$',                 .proc_id = zsvsheet_builtin_proc_move_last_col, },
  { .ch = KEY_SLEFT,           .proc_id = zsvsheet_builtin_proc_move_first_col,},
  { .ch = KEY_SRIGHT,          .proc_id = zsvsheet_builtin_proc_move_last_col, },

  { .ch = 'k',                 .proc_id = zsvsheet_builtin_proc_move_up,       },
  { .ch = 'j',                 .proc_id = zsvsheet_builtin_proc_move_down,     },
  { .ch = 'h',                 .proc_id = zsvsheet_builtin_proc_move_left,     },
  { .ch = 'l',                 .proc_id = zsvsheet_builtin_proc_move_right,    },
  { .ch = KEY_UP,              .proc_id = zsvsheet_builtin_proc_move_up,       },
  { .ch = KEY_DOWN,            .proc_id = zsvsheet_builtin_proc_move_down,     },
  { .ch = KEY_LEFT,            .proc_id = zsvsheet_builtin_proc_move_left,     },
  { .ch = KEY_RIGHT,           .proc_id = zsvsheet_builtin_proc_move_right,    },
  { .ch = '\t',                .proc_id = zsvsheet_builtin_proc_move_right,    },
  { .ch = KEY_BTAB,            .proc_id = zsvsheet_builtin_proc_move_left,     },

  { .ch = ZSVSHEET_CTRL('d'),  .proc_id = zsvsheet_builtin_proc_pg_down,       },
  { .ch = ZSVSHEET_CTRL('u'),  .proc_id = zsvsheet_builtin_proc_pg_up,         },
  { .ch = KEY_NPAGE,           .proc_id = zsvsheet_builtin_proc_pg_down,       },
  { .ch = KEY_PPAGE,           .proc_id = zsvsheet_builtin_proc_pg_up,         },

  {
    .ch = 'g',
    .ch_name = "g g",
    .proc_id = zsvsheet_builtin_proc_move_top,
    .handler = zsvsheet_vim_g_key_binding_dmux_handler
  },
  { .ch = 'G',                 .proc_id = zsvsheet_builtin_proc_move_bottom,   },
  /* Shift up/down also move you to the top/bottom of the page
   * TODO: Figure out how to map KEY_SUP and KEY_SDOWN (curses doesn't implement)
   */
  // { .ch = KEY_SUP,             .proc_id = zsvsheet_builtin_proc_move_top,      },
  // { .ch = KEY_SDOWN,           .proc_id = zsvsheet_builtin_proc_move_bottom,   },

  { .ch = '/',                 .proc_id = zsvsheet_builtin_proc_find,          },
  { .ch = 'n',                 .proc_id = zsvsheet_builtin_proc_find_next,     },
  /* next to n on purpose: the help screen lists bindings in this order, and the find keys
     belong together there */
  { .ch = 'N',                 .proc_id = zsvsheet_builtin_proc_find_prev,     },

  { .ch = '|',                 .proc_id = zsvsheet_builtin_proc_goto_column,   },
  { .ch = '\\',                .proc_id = zsvsheet_builtin_proc_goto_column_next, },

  /* Open is a subcommand only in vim. Keeping the binding for now */
  { .ch = 'e',                 .proc_id = zsvsheet_builtin_proc_open_file,     },
  { .ch = 'f',                 .proc_id = zsvsheet_builtin_proc_filter,        },
  { .ch = 'F',                 .proc_id = zsvsheet_builtin_proc_filter_this,    },
  { .ch = ':',                 .proc_id = zsvsheet_builtin_proc_subcommand,    },
  { .ch = '?',                 .proc_id = zsvsheet_builtin_proc_help,          },
  { .ch = '\n',                .proc_id = zsvsheet_builtin_proc_newline,       },
  { .ch = '\r',                .proc_id = zsvsheet_builtin_proc_newline,       },
  { .ch = 'v',                 .proc_id = zsvsheet_builtin_proc_pivot_cur_col, },
  { .ch = 'V',                 .proc_id = zsvsheet_builtin_proc_pivot_expr,    },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_sqlfilter,
  },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_errors,
  },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_errors_clear,
  },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_compare,
  },
  /* appended after the compare block so existing help-screen row numbers
     (asserted by test-sheet-20) do not shift */
  { .ch = 'o',                 .proc_id = zsvsheet_builtin_proc_sort_cur_col,  },
  { .ch = 'O',                 .proc_id = zsvsheet_builtin_proc_sort_cur_col_desc, },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_sort_expr,
  },
  { .ch = 'i',                 .proc_id = zsvsheet_builtin_proc_edit,          },
  {
    .ch = '\0',
    .ch_name = ":w",
    .proc_id = zsvsheet_builtin_proc_write,
  },
  {
    .ch = '\0',
    .ch_name = ":q!",
    .proc_id = zsvsheet_builtin_proc_quit_force,
  },
  {
    .ch = '\0',
    .ch_name = ":editmode",
    .proc_id = zsvsheet_builtin_proc_edit_mode,
  },
  { .ch = ZSVSHEET_KEY_COPY,   .proc_id = zsvsheet_builtin_proc_copy_cell,     },
  /* Command-only, like :q and :w above: the help screen ('?') lists them, and they keep
     their usual action if given a key later */
  {
    .ch = '\0',
    .ch_name = ":hide-column",
    .proc_id = zsvsheet_builtin_proc_hide_column,
  },
  {
    .ch = '\0',
    .ch_name = ":unhide-column",
    .proc_id = zsvsheet_builtin_proc_unhide_column,
  },
  /* <ctrl>o sequences, which zsvsheet_struct_key() reads before any binding in either mode;
     ch_name is what the help screen shows, naming the ZSVSHEET_STRUCT_KEY_* keys (struct-ops.c) */
  {
    .ch = '\0',
    .ch_name = "<ctrl>o o, O",
    .proc_id = zsvsheet_builtin_proc_insert_row,
  },
  {
    .ch = '\0',
    .ch_name = "<ctrl>o d d, d r",
    .proc_id = zsvsheet_builtin_proc_delete_row,
  },
  {
    .ch = '\0',
    .ch_name = "<ctrl>o c, C",
    .proc_id = zsvsheet_builtin_proc_insert_col,
  },
  {
    .ch = '\0',
    .ch_name = "<ctrl>o d c",
    .proc_id = zsvsheet_builtin_proc_delete_col,
  },
  {
    .ch = '\0',
    .ch_name = ":save",
    .proc_id = zsvsheet_builtin_proc_save,
  },
  {
    .ch = '\0',
    .ch_name = ":save-rownum",
    .proc_id = zsvsheet_builtin_proc_save_rownum,
  },
  { .ch = 'u',                 .proc_id = zsvsheet_builtin_proc_undo,          },
  { .ch = ZSVSHEET_CTRL('r'),  .proc_id = zsvsheet_builtin_proc_redo,          },
  { .ch = -1                                                                   }
};
/* clang-format on */

void zsvsheet_register_vim_key_bindings(void) {
  zsvsheet_register_builtin_key_bindings(zsvsheet_vim_key_bindings);
}

/*
 * EMACS key bindings
 */

zsvsheet_status zsvsheet_emacs_Cx_key_binding_dmux_handler(struct zsvsheet_key_binding_context *ctx) {
  if (ctx->ch == ZSVSHEET_CTRL('c'))
    return zsvsheet_proc_invoke_from_keypress(zsvsheet_builtin_proc_quit, ctx->ch, ctx->subcommand_context);
  return zsvsheet_status_ok;
}

zsvsheet_status zsvsheet_emacs_Cf_key_binding_dmux_handler(struct zsvsheet_key_binding_context *ctx) {
  if (ctx->prev_ch == ZSVSHEET_CTRL('x') && ctx->ch == ZSVSHEET_CTRL('f'))
    return zsvsheet_proc_invoke_from_keypress(zsvsheet_builtin_proc_open_file, ctx->ch, ctx->subcommand_context);
  return zsvsheet_status_ok;
}

zsvsheet_status zsvsheet_emacs_Cs_key_binding_dmux_handler(struct zsvsheet_key_binding_context *ctx) {
  (void)(ctx);
  return zsvsheet_status_ok;
}

/* clang-format off */
struct zsvsheet_key_binding zsvsheet_emacs_key_bindings[] = {
  { .ch = ZSVSHEET_KEY_ESC,    .proc_id = zsvsheet_builtin_proc_escape,        },
  {
    .ch = KEY_RESIZE,
    .proc_id = zsvsheet_builtin_proc_resize,
    .hidden = 1,
  },
  { .ch = ZSVSHEET_CTRL('a'),  .proc_id = zsvsheet_builtin_proc_move_first_col,},
  { .ch = ZSVSHEET_CTRL('e'),  .proc_id = zsvsheet_builtin_proc_move_last_col,},

  { .ch = KEY_UP,              .proc_id = zsvsheet_builtin_proc_move_up,       },
  { .ch = KEY_DOWN,            .proc_id = zsvsheet_builtin_proc_move_down,     },
  { .ch = KEY_LEFT,            .proc_id = zsvsheet_builtin_proc_move_left,     },
  { .ch = KEY_RIGHT,           .proc_id = zsvsheet_builtin_proc_move_right,    },
  { .ch = '\t',                .proc_id = zsvsheet_builtin_proc_move_right,    },
  { .ch = KEY_BTAB,            .proc_id = zsvsheet_builtin_proc_move_left,     },

  { .ch = ZSVSHEET_CTRL('v'),  .proc_id = zsvsheet_builtin_proc_pg_down,       },
  { .ch = ZSVSHEET_CTRL('u'),  .proc_id = zsvsheet_builtin_proc_pg_up,         },
  { .ch = ZSVSHEET_KEY_COPY,   .proc_id = zsvsheet_builtin_proc_copy_cell,     },
  { .ch = KEY_NPAGE,           .proc_id = zsvsheet_builtin_proc_pg_down,       },
  { .ch = KEY_PPAGE,           .proc_id = zsvsheet_builtin_proc_pg_up,         },

  // TODO: find is ctrl-s in emacs, pressed again causes find next.
  //       zsvsheet_keys_reach_app() (terminal.h) lets ctrl-s reach the app.
  //{ .ch = ZSVSHEET_CTRL('s'),     .handler = zsvsheet_emacs_Cs_key_binding_dmux_handler, },

  { .ch = ZSVSHEET_CTRL('f'),     .handler = zsvsheet_emacs_Cf_key_binding_dmux_handler,  },
  /* No such thing in emacs, find a more suitable binding */
  { .ch = 'f',                    .proc_id = zsvsheet_builtin_proc_filter,        },
  { .ch = 'F',                    .proc_id = zsvsheet_builtin_proc_filter_this,   },
  { .ch = '|',                    .proc_id = zsvsheet_builtin_proc_goto_column,   },
  { .ch = '\\',                   .proc_id = zsvsheet_builtin_proc_goto_column_next, },
  { .ch = ZSVSHEET_CTRL('h'),     .proc_id = zsvsheet_builtin_proc_help,          },
  { .ch = '\n',                   .proc_id = zsvsheet_builtin_proc_newline,       },
  { .ch = '\r',                   .proc_id = zsvsheet_builtin_proc_newline,       },

  { .ch = 'v',                    .proc_id = zsvsheet_builtin_proc_pivot_cur_col, },
  { .ch = 'V',                    .proc_id = zsvsheet_builtin_proc_pivot_expr,    },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_sqlfilter,
  },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_errors,
  },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_errors_clear,
  },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_compare,
  },
  /* appended after the compare block so existing help-screen row numbers
     (asserted by test-sheet-20) do not shift */
  { .ch = 'o',                    .proc_id = zsvsheet_builtin_proc_sort_cur_col,  },
  { .ch = 'O',                    .proc_id = zsvsheet_builtin_proc_sort_cur_col_desc, },
  {
    .ch = '\0',
    .ch_name = "",
    .proc_id = zsvsheet_builtin_proc_sort_expr,
  },

  { .ch = -1                                                          }
};
/* clang-format on */

void zsvsheet_register_emacs_key_bindings(void) {
  zsvsheet_register_builtin_key_bindings(zsvsheet_emacs_key_bindings);
}

struct zsvsheet_ch_name {
  int ch;
  const char *name;
};

/* clang-format off */
struct zsvsheet_ch_name zsvsheet_common_ch_names[] = {
  { .ch = KEY_RESIZE,         .name = "<resize>"        },
  { .ch = ZSVSHEET_KEY_ESC,   .name = "<esc>"           },
  { .ch = KEY_SLEFT,          .name = "<shift><left>"   },
  { .ch = KEY_SRIGHT,         .name = "<shift><right>"  },
  { .ch = KEY_UP,             .name = "<up>"            },
  { .ch = KEY_DOWN,           .name = "<down>"          },
  { .ch = KEY_LEFT,           .name = "<left>"          },
  { .ch = KEY_RIGHT,          .name = "<right>"         },
  { .ch = '\t',               .name = "<tab>"           },
  { .ch = KEY_BTAB,           .name = "<shift><tab>"    },
  { .ch = ZSVSHEET_CTRL('a'), .name = "<ctrl>a"         },
  { .ch = ZSVSHEET_CTRL('c'), .name = "<ctrl>c"         },
  { .ch = ZSVSHEET_CTRL('d'), .name = "<ctrl>d"         },
  { .ch = ZSVSHEET_CTRL('e'), .name = "<ctrl>e"         },
  { .ch = ZSVSHEET_CTRL('f'), .name = "<ctrl>f"         },
  { .ch = ZSVSHEET_CTRL('h'), .name = "<ctrl>f"         },
  { .ch = ZSVSHEET_CTRL('r'), .name = "<ctrl>r"         },
  { .ch = ZSVSHEET_CTRL('u'), .name = "<ctrl>u"         },
  { .ch = ZSVSHEET_CTRL('v'), .name = "<ctrl>v"         },
  { .ch = KEY_NPAGE,          .name = "<page up>"       },
  { .ch = KEY_PPAGE,          .name = "<page down>"     },
  { .ch = -1                                            },
};
/* clang-format on */

const char *zsvsheet_key_binding_ch_name(struct zsvsheet_key_binding *binding) {
  if (binding->ch_name)
    return binding->ch_name;

  for (int i = 0; zsvsheet_common_ch_names[i].ch != -1; i++) {
    if (zsvsheet_common_ch_names[i].ch == binding->ch)
      return zsvsheet_common_ch_names[i].name;
  }

  return keyname(binding->ch);
}
