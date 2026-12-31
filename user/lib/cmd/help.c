/* c2o-cmd's help, all of it from the table. Our own code. */
#include "internal.h"

void cmd_name(struct cmd_run *r, struct cmd_out *o, const struct cmd *c) {
    cmd_put(o, r->t->name);
    if (*c->words) cmd_put(o, " ");
    cmd_put(o, c->words);
}

static void with_args(struct cmd_run *r, const struct cmd *c) {
    cmd_name(r, r->o, c);
    if (*c->args) cmd_put(r->o, " ");
    cmd_put(r->o, c->args);
}
static size_t args_width(struct cmd_run *r, const struct cmd *c) {
    return c_len(r->t->name) + c_len(c->words) + (*c->words != 0) + c_len(c->args) + (*c->args != 0);
}

/* Every command below up, one line each. */
static int below(struct cmd_run *r, const struct cmd *up, const char *head) {
    size_t width = 0;
    int n = 0;
    for (int k = 0; k < r->t->n; k++) {
        const struct cmd *c = &r->t->cmd[k];
        if (cmd_below(up, c) && args_width(r, c) > width) width = args_width(r, c);
    }
    for (int k = 0; k < r->t->n; k++) {
        const struct cmd *c = &r->t->cmd[k];
        if (!cmd_below(up, c)) continue;
        if (!n++) cmd_put(r->o, head);
        cmd_put(r->o, "  ");
        with_args(r, c);
        for (size_t i = args_width(r, c); i < width + 2; i++) cmd_put(r->o, " ");
        cmd_put(r->o, c->summary);
        cmd_put(r->o, "\n");
    }
    return n;
}
void cmd_list(struct cmd_run *r) { below(r, &r->t->cmd[0], ""); }

/* "  -c, --count N  ", or only how wide that is. */
static size_t flag_line(struct cmd_out *o, char letter, const char *name, const char *value, const char *help, size_t width) {
    size_t w = 8 + c_len(name) + (value ? 1 + c_len(value) : 0);
    if (!o) return w;
    char l[7] = { ' ', ' ', '-', letter, ',', ' ', 0 };
    cmd_put(o, letter ? l : "      ");
    cmd_put(o, "--");
    cmd_put(o, name);
    if (value) cmd_put(o, " ");
    if (value) cmd_put(o, value);
    for (size_t i = w; i < width + 2; i++) cmd_put(o, " ");
    cmd_put(o, help);
    cmd_put(o, "\n");
    return w;
}
static size_t flag_lines(struct cmd_out *o, const struct cmd *c, const struct cmd *version, size_t width) {
    const struct { char letter; const char *name, *help; int opt; } own[] = {
        { 'j', "json", "the answer as JSON", CMD_JSON }, { 'y', "yes", "don't ask first", CMD_ASKS },
        { 'h', "help", "this page", 0 },
    };
    size_t most = 0, w;
    for (int k = 0; k < c->flags; k++) {
        const struct cmd_flag *f = &c->flag[k];
        if ((w = flag_line(o, f->letter, f->name, f->value, f->help, width)) > most) most = w;
    }
    for (int k = 0; k < 3; k++)
        if (!own[k].opt || (c->opts & own[k].opt))
            if ((w = flag_line(o, own[k].letter, own[k].name, 0, own[k].help, width)) > most) most = w;
    if (version && (w = flag_line(o, 0, "version", 0, version->summary, width)) > most) most = w;
    return most;
}

void cmd_help(struct cmd_run *r, const struct cmd *c) {
    struct cmd_out *o = r->o;
    cmd_name(r, o, c);
    if (c->flags || c->opts & (CMD_JSON | CMD_ASKS)) cmd_put(o, " [flags]");
    if (*c->args) cmd_put(o, " ");
    cmd_put(o, c->args);
    cmd_put(o, "\n  ");
    cmd_put(o, c->summary);
    cmd_put(o, "\n\n");
    if (c->more) {
        cmd_put(o, c->more);
        cmd_put(o, "\n");
    }
    cmd_put(o, "Flags\n");
    const struct cmd *version = cmd_find(r->t, 1, (char *[]){ "version" });
    flag_lines(o, c, version, flag_lines(0, c, version, 0));
    cmd_put(o, "\nExamples\n");
    for (int i = 0; i < 3 && c->example[i]; i++) {
        cmd_put(o, "  ");
        cmd_put(o, c->example[i]);
        cmd_put(o, "\n");
    }
    below(r, c, "\nBelow it\n");
    if (!c->old) return;
    cmd_put(o, "\nShort name: ");
    cmd_put(o, c->old);
    if (*c->old_args) cmd_put(o, " ");
    cmd_put(o, c->old_args);
    cmd_put(o, "\n");
}

void cmd_help_old(struct cmd_run *r, const struct cmd *c) {
    struct cmd_out *o = r->o;
    const char *name;
    cmd_put_n(o, c->old, cmd_word(c->old, 0, &name));
    if (*c->old_args) cmd_put(o, " ");
    cmd_put(o, c->old_args);
    cmd_put(o, "\n  ");
    cmd_put(o, c->summary);
    cmd_put(o, "\n\nMore than that: ");
    cmd_put(o, r->t->name);
    cmd_put(o, " help ");
    cmd_put(o, c->words);
    cmd_put(o, "\n");
}

void cmd_exit_codes(struct cmd_run *r) {
    cmd_put(r->o, "What a command ends with\n    0  done\n");
    for (int k = 0; k < CMD_KINDS; k++) {
        cmd_put(r->o, "    ");
        cmd_num(r->o, (uint64_t)cmd_kinds[k].exit);
        cmd_put(r->o, "  ");
        cmd_put(r->o, cmd_kinds[k].text);
        cmd_put(r->o, "\n");
    }
    cmd_put(r->o, "  130  stopped by Ctrl-C\n");
}
