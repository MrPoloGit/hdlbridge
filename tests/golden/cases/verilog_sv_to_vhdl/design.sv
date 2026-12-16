// A package's types and constants, a packed struct, 'unique case', 'inside' and a pattern.
package bus_pkg;
  localparam int Width = 8;
  typedef enum logic [1:0] { IDLE, BUSY, DONE } state_e;
  typedef struct packed {
    logic             valid;
    logic [Width-1:0] data;
  } beat_t;
endpackage

module sv_types
  import bus_pkg::*;
(
    input  logic    clk_i,
    input  beat_t   beat_i,
    output beat_t   beat_o,
    output state_e  state_o
);
  state_e state_q;

  always_ff @(posedge clk_i) begin
    unique case (state_q)
      IDLE: if (beat_i.valid) state_q <= BUSY;
      BUSY: if (beat_i.data inside {8'h00, [8'hf0 : 8'hff]}) state_q <= DONE;
      default: state_q <= IDLE;
    endcase
  end

  assign beat_o = (state_q == DONE) ? '{valid: 1'b1, data: beat_i.data} : '0;
  assign state_o = state_q;
endmodule
