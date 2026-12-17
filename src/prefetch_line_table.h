#ifndef __PREFETCH_LINE_TABLE_H__
#define __PREFETCH_LINE_TABLE_H__

#include "globals/global_types.h"

typedef struct Icache_Stage_struct Icache_Stage;

#ifdef __cplusplus
extern "C" {
#endif

void prefetch_line_table_init(Icache_Stage* ic);
void prefetch_line_table_insert(Icache_Stage* ic, Addr line_addr);
Flag prefetch_line_table_contains(Icache_Stage* ic, Addr line_addr);

#ifdef __cplusplus
}
#endif

#endif /* __PREFETCH_LINE_TABLE_H__ */
