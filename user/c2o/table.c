/* Every command of /bin/c2o: this table is all that the parser, the help
 * and the short names know about them (docs/modules/commands.md says how to
 * add one). Our own code. */
#include "run.h"

static const struct cmd_flag net_flags[] = {
    { "all", 0, "also the counters that are 0", 0, 0, 'a' },
};
static const struct cmd_flag ping_flags[] = {
    { "count", "N", "how many questions (4)", 1, 1000000, 'c' },
    { "size", "BYTES", "how much each one carries (56)", 0, 65000, 's' },
    { "every", "MS", "the time between two (1000)", 0, 1000000, 'i' },
};
static const struct cmd_flag disk_flags[] = {
    { "bytes", 0, "exact numbers", 0, 0, 'b' },
};
static const struct cmd_flag mount_flags[] = {
    { "read-only", 0, "nothing on it can be changed", 0, 0, 'r' },
};
#define FLAGS(f) (f), sizeof(f) / sizeof((f)[0])

static const struct cmd table[] = {
    { .words = "", .args = "", .summary = "what there is", .run = run_all },

    { "net", "", "interfaces, addresses and routes",
      "Counters are shown to an administrator.\n",
      FLAGS(net_flags), 0, 0, CMD_JSON, { "c2o net", "c2o net --all", "c2o net --json" },
      "netinfo", "[-a]", run_net, old_netinfo },
    { "net ping", "HOST", "asks a host to answer, and times it", 0,
      FLAGS(ping_flags), 1, 1, 0, { "c2o net ping 10.0.2.2", "c2o net ping --count 10 --every 200 10.0.2.2" },
      "ping", "[-c count] [-s bytes] [-i ms] address", run_ping, old_ping },
    { "net connect", "HOST PORT", "connects: what you type goes there",
      "The end of what you type (Ctrl-D) ends your side; it is over when the other\n"
      "side ends, too.\n",
      0, 0, 2, 2, 0, { "c2o net connect 10.0.2.2 80" },
      "nc", "address port | nc -l port", run_connect, old_nc },
    { "net listen", "PORT", "takes one connection on that port", 0,
      0, 0, 1, 1, 0, { "c2o net listen 7000" },
      "nc -l", "port", run_listen, 0 },

    { "disk", "[/DIR...]", "what is mounted, how big it is and what is free", 0,
      FLAGS(disk_flags), 0, 255, CMD_JSON | CMD_PATHS, { "c2o disk", "c2o disk /data", "c2o disk --json" },
      "df", "[dir...]", run_disk, old_df },
    { "disk mount", "DEVICE DIR", "shows a disk's files in a directory that is there", 0,
      FLAGS(mount_flags), 2, 2, 0, { "c2o disk mount /dev/vd0p4 /data", "c2o disk mount --read-only /dev/vd0p4 /data" },
      "mount", "[-r] device dir | mount", run_mount, old_mount },
    { "disk unmount", "DIR...", "saves everything on it, then takes it away", 0,
      0, 0, 1, 255, 0, { "c2o disk unmount /data" },
      "umount", "dir...", run_unmount, old_umount },
    { "disk sync", "", "saves everything that isn't on the disks yet", 0,
      0, 0, 0, 0, 0, { "c2o disk sync" },
      "sync", "", run_sync, old_sync },

    { "packs", "", "the support packs that are installed", 0,
      0, 0, 0, 0, CMD_JSON, { "c2o packs", "c2o packs --json" },
      "hub", "list | hub install file | hub remove name", run_packs, old_hub },
    { "packs install", "FILE", "checks a pack's signature and installs it", 0,
      0, 0, 1, 1, 0, { "c2o packs install /host/windows-support.c2pack" },
      "hub install", "file", run_install, 0 },
    { "packs remove", "NAME", "removes a pack, unless something uses it", 0,
      0, 0, 1, 1, CMD_ASKS, { "c2o packs remove windows-support", "c2o packs remove --yes windows-support" },
      "hub remove", "name", run_remove, 0 },

    { "version", "", "which C2O this is", 0,
      0, 0, 0, 0, CMD_JSON, { "c2o version", "c2o version --json" }, 0, 0, run_version, 0 },
    { "help", "[COMMAND]", "more about a command, or about exit-codes", 0,
      0, 0, 0, 4, 0, { "c2o help net ping", "c2o help exit-codes" }, 0, 0, run_help, 0 },
};
const struct cmd_table c2o_table = { "c2o", "C2O: one command to look at this machine and to change it.",
                                     table, sizeof table / sizeof table[0] };
