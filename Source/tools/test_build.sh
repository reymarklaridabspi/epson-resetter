#!/bin/sh
# Builds the Linux test host (same server code, POSIX platform layer) and the SNMP codec unit test.
cd "$(dirname "$0")/.." || exit 1
# test fixtures that are not shipped twice: the fake engine reads the real model database, and a previous run's "already reset" marker must not leak in
cp -n ../engine/database.json tests/engine/database.json 2>/dev/null
rm -f tests/engine/.used
python3 tools/gen_ui.py >/dev/null &&
gcc -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -o /tmp/erp_test native/erp.c native/snmp.c native/collect.c native/plat_posix.c native/ui_data.c -lpthread &&
gcc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -o /tmp/snmp_test tests/test_snmp.c native/snmp.c &&
gcc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -o /tmp/collect_test tests/test_collect.c native/collect.c native/snmp.c native/plat_posix.c -lpthread
