// The package's own comment.
package defs;
  localparam int unsigned Width = 4; // trailing on Width
  typedef enum logic [1:0] {Idle, Run, Stop} state_e;
  typedef struct packed { logic valid; logic [Width-1:0] data; } item_t;
endpackage
