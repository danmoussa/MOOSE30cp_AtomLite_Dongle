// MOOSE30 identity: answers HELLO with IDENT, keeps the heartbeat, tracks the link.
#pragma once

#include <stdbool.h>

void moose_id_start(void);
bool moose_id_linked(void);
