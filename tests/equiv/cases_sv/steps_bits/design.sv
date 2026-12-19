// '++i' and '--i' as loop steps and statements, and '$bits' of concatenations and of '?:'.
module steps_bits #(
    parameter int unsigned W = 8
) (
    input  logic [W-1:0] d_i,
    input  logic [3:0]   c_i,
    input  logic         en_i,
    output logic [W-1:0] onehot_o,
    output logic [W-1:0] reversed_o,
    output logic [3:0]   ones_o,
    output logic [3:0]   zeros_o,
    output logic [W+4:0] packed_o,
    output logic [7:0]   total_o,
    output logic [7:0]   wider_o
);
  localparam int unsigned NumBits = $bits({d_i, {c_i, en_i}});
  localparam int unsigned Wider = $bits(en_i ? c_i : d_i);

  logic [NumBits-1:0] buffer;
  logic [$bits({c_i, en_i})-1:0] low;

  for (genvar i = 0; i < W; ++i) begin : g_out
    assign onehot_o[i] = (d_i[2:0] == 3'(i)) & en_i;
  end

  always_comb begin
    for (int k = W - 1; k >= 0; --k) reversed_o[W-1-k] = d_i[k];
  end

  always_comb begin
    ones_o  = '0;
    zeros_o = 4'd8;
    for (int k = 0; k < 8; ++k) begin
      if (d_i[k]) begin
        ++ones_o;
        --zeros_o;
      end
    end
  end

  assign low      = {c_i, en_i};
  assign buffer   = {d_i, low};
  assign packed_o = buffer;
  assign total_o  = 8'(NumBits);
  assign wider_o  = 8'(Wider);
endmodule
