/* c2o packs: install, remove and list support packs (K7), and hub, its
 * short name. Downloading packs from getc2o.com comes later. Our own code. */
#include "c2o.h"
#include "run.h"

#define PACKS 32
static struct c2o_packinfo info[PACKS];

static void row(struct cmd_out *o, const struct c2o_packinfo *p) {
    cmd_text(o, p->name);
    cmd_put(o, " ");
    cmd_text(o, p->version);
    cmd_put(o, " (serial ");
    cmd_num(o, p->serial);
    cmd_put(o, ", ");
    cmd_num(o, p->nfiles);
    cmd_put(o, p->nfiles == 1 ? " file" : " files");
    if (p->module) cmd_put(o, ", kernel module loaded");
    cmd_put(o, ")\n");
}

int run_packs(struct cmd_run *r) {
    long n = sys_pack_list(info, PACKS);
    if (n < 0) return trouble(r, CMD_PACK, r->old ? "list" : "the packs", n);
    if (n > PACKS) n = PACKS;
    struct cmd_json j;
    if (r->json) {
        cmd_json_start(&j, r->o, "c2o.packs/1");
        cmd_json_list(&j, "packs");
    }
    int shown = 0;
    for (long i = 0; i < n; i++) {
        const struct c2o_packinfo *p = &info[i];
        if (!p->installed) continue;
        shown++;
        if (!r->json) {
            row(r->o, p);
            continue;
        }
        cmd_json_object(&j, 0);
        cmd_json_str(&j, "name", p->name);
        cmd_json_str(&j, "version", p->version);
        cmd_json_num(&j, "serial", p->serial);
        cmd_json_num(&j, "files", p->nfiles);
        cmd_json_bool(&j, "module", p->module != 0);
        cmd_json_close(&j);
    }
    if (r->json) cmd_json_end(&j);
    else if (!shown) cmd_put(r->o, r->old ? "hub: no packs installed\n" : "no packs installed\n");
    return 0;
}

static int done(struct cmd_run *r, const char *what, const char *name, long e) {
    if (e) return trouble(r, CMD_PACK, name, e);
    if (r->old) cmd_put(r->o, "hub: ");
    cmd_put(r->o, what);
    cmd_text(r->o, name);
    cmd_put(r->o, "\n");
    return 0;
}
static int install(struct cmd_run *r, const char *file) {
    return done(r, "installed ", file, sys_pack_install(file, strlen(file)));
}
static int take_away(struct cmd_run *r, const char *name) {
    return done(r, "removed ", name, sys_pack_remove(name, strlen(name)));
}

int run_install(struct cmd_run *r) { return install(r, r->argv[0]); }
int run_remove(struct cmd_run *r) {
    int no = cmd_confirm(r, "Remove the pack ", r->argv[0]);
    return no ? no : take_away(r, r->argv[0]);
}

int old_hub(struct cmd_run *r, int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "list")) return run_packs(r);
    if (argc == 3 && !strcmp(argv[1], "install")) return install(r, argv[2]);
    if (argc == 3 && !strcmp(argv[1], "remove")) return take_away(r, argv[2]);
    cmd_put(r->o, "usage: hub list | hub install FILE | hub remove NAME\n");
    return 1;
}
