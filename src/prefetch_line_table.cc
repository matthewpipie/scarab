#include "prefetch_line_table.h"

#include <deque>
#include <unordered_set>

#include "globals/assert.h"

#include "core.param.h"

#include "icache_stage.h"

/* Tracks the last FDIP_PREFETCH_LINE_TABLE_SIZE cache-line addresses that FDIP actually sent a
   prefetch memory request for -- i.e. ones that missed the icache's own residency filter in
   pref_issue() (a filter hit, line already resident, never reaches here). A line found here is
   served straight from this table, without the real icache array ever being touched: unlike
   FTQ_ICACHE_PREFETCH_BUFFER_ENABLE's per-FT flag, this table is keyed globally by address and
   outlives any single FT, so it survives FTQ squashes that would otherwise discard
   already-arrived prefetch data along with the flushed FT. */
typedef struct Prefetch_Line_Table_Cpp_struct {
  std::unordered_set<Addr> present;
  std::deque<Addr> fifo;
} Prefetch_Line_Table_Cpp;

void prefetch_line_table_init(Icache_Stage* ic) {
  ASSERT(0, ic);
  if (ic->prefetch_line_table)
    return;
  ic->prefetch_line_table = new Prefetch_Line_Table_Cpp();
}

void prefetch_line_table_insert(Icache_Stage* ic, Addr line_addr) {
  ASSERT(0, ic && ic->prefetch_line_table);
  Prefetch_Line_Table_Cpp* table = (Prefetch_Line_Table_Cpp*)ic->prefetch_line_table;

  if (table->present.count(line_addr))
    return;  // already tracked: leave its existing FIFO position alone

  table->present.insert(line_addr);
  table->fifo.push_back(line_addr);
  if (table->fifo.size() > FDIP_PREFETCH_LINE_TABLE_SIZE) {
    Addr evicted = table->fifo.front();
    table->fifo.pop_front();
    table->present.erase(evicted);
  }
}

Flag prefetch_line_table_contains(Icache_Stage* ic, Addr line_addr) {
  ASSERT(0, ic && ic->prefetch_line_table);
  Prefetch_Line_Table_Cpp* table = (Prefetch_Line_Table_Cpp*)ic->prefetch_line_table;
  return table->present.count(line_addr) != 0;
}
