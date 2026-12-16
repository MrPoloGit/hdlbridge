// Packed arrays of several dimensions, unpacked constant arrays, '$bits', casts, 'inside' and
// loops with their own counters.
module arrays #(
    parameter int unsigned Lanes = 4,
    parameter int unsigned Size = 8,
    parameter int unsigned Extra = 0
) (
    input  logic                        clk_i,
    input  logic [Lanes-1:0][Size-1:0]  lanes_i,
    input  logic [1:0]                  pick_i,
    input  logic signed [Size-1:0]      offset_i,
    output logic [Size-1:0]             picked_o,
    output logic [Lanes-1:0][Size-1:0]  swapped_o,
    output logic [15:0]                 extended_o,
    output logic [Size-1:0]             looked_o,
    output logic [3:0]                  nibble_o,
    output logic                        special_o,
    output logic [7:0]                  total_o,
    output logic [31:0]                 size_o
);
  localparam logic [Size-1:0] Table[4] = '{8'h01, 8'h23, 8'h45, 8'h67};

  logic [1:0][3:0] pair;
  logic [Lanes-1:0][Size-1:0] store_q;

  assign picked_o = lanes_i[pick_i];
  assign looked_o = Table[pick_i];
  assign pair = {lanes_i[0][3:0], lanes_i[1][7:4]};
  assign nibble_o = pair[pick_i[0]];
  assign extended_o = 16'(offset_i);
  assign special_o = picked_o inside {8'h00, [8'h10 : 8'h1f], 8'b1???_0000};
  assign size_o = 32'($bits(lanes_i));

  always_comb begin
    for (int unsigned i = 0; i < Lanes; i++) begin
      swapped_o[i] = store_q[Lanes - 1 - i];
    end
  end

  always_comb begin
    total_o = '0;
    for (int i = 0; i < Lanes; i += 1) begin
      total_o += 8'(lanes_i[i][0]);
    end
    // No iterations at all: 'Extra - 1' of an unsigned zero must not become the bound.
    for (int unsigned i = 0; i < Extra; i++) begin
      total_o += 8'(lanes_i[i][1]);
    end
  end

  always_ff @(posedge clk_i) begin
    store_q <= lanes_i;
  end
endmodule
