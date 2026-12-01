/* The personality registry (personality.h). Our own code. Personalities
 * register at boot; K7's modules will need a lock here. */
#include "personality.h"

static const struct personality *table[PERSONALITY_MAX];
static int count;

static int same_name(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

int personality_register(const struct personality *p) {
    if (!p || !p->name || !p->name[0] || !p->dispatch || p->nr_reg > 30 || count == PERSONALITY_MAX)
        return -1;
    for (int i = 0; i < count; i++)
        if (table[i] == p || table[i]->svc_imm == p->svc_imm || same_name(table[i]->name, p->name))
            return -1;
    table[count++] = p;
    return 0;
}

const struct personality *personality_find(const char *name) {
    if (!name || !name[0]) return 0;
    for (int i = 0; i < count; i++)
        if (same_name(table[i]->name, name)) return table[i];
    return 0;
}

void personality_reset(void) { count = 0; }
