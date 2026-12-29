#pragma once
#include <json-c/json.h>
#include <systemd/sd-journal.h>
#include <stdbool.h>
typedef json_object J;
#define obj json_object_new_object
#define arr json_object_new_array
#define put json_object_object_add
#define add json_object_array_add
#define str json_object_new_string
#define num json_object_new_int64
#define real json_object_new_double
#define get json_object_object_get
#define each json_object_object_foreach
#define encode(x) json_object_to_json_string_ext((x), JSON_C_TO_STRING_PLAIN)
#define drop json_object_put
enum page {OVERVIEW,CPU,POWER,STORAGE,NETWORK,SERVICES,LOGS,PROCESSES,RAM,TREND,NPAGES};
J *snapshot(enum page id, double now);
J *details(bool docker);
J *wireless(void);
J *addresses(void);
J *traffic(void);
J *text(const char *path);
sd_journal *open_journal(void);
J *journal_entries(sd_journal *journal,bool power);
