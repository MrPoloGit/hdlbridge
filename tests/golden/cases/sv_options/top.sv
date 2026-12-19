/* Block comment above the module. */
module top import defs::*; (
    input  logic             clk_i,   // the clock
    input  logic [Width-1:0] signal,  // a name VHDL reserves
    output logic [Width-1:0] q_o
);
  state_e state_q; // state
  item_t  item;
  logic   Data, data;

  // Fill the item.
  assign item = '{valid: 1'b1, data: signal};
  assign Data = item.valid;
  assign data = Data;

  always_ff @(posedge clk_i) begin
    // advance
    unique case (state_q)
      Idle:    state_q <= Run;
      Run:     state_q <= Stop; // nearly done
      default: state_q <= Idle;
    endcase
    q_o <= data ? item.data : '0;
  end
endmodule

// The same rename again: the name map lists it once.
module again(input logic signal, output logic y);
  always_comb begin
    case (signal)
      1'b0: y = 1'b0; // zero
      default: y = 1'b1;
    endcase
    if (signal) y = 1'b1; // inline if
  end
endmodule
