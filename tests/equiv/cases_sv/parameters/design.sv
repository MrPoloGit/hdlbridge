// Parameters that size one another, arithmetic on them, and names that sibling blocks share.
module tile #(
    parameter int unsigned Width = 4,
    parameter logic [Width-1:0] ResetValue = '0,
    localparam int Half = Width / 2,
    parameter logic [Half-1:0] Flip = '0,
    parameter bit Registered = 0,
    parameter int Mode = 2,
    parameter int Other = 1
) (
    input  logic             clk_i,
    input  logic             rst_ni,
    input  logic [Width-1:0] data_i,
    input  logic [1:0]       sel_i,
    output logic [Width-1:0] data_o,
    output logic [31:0]      math_o,
    output logic [Half-1:0]  half_o,
    output logic             low_o,
    output logic [Width-1:0] slot_o
);
  localparam int Both = Mode && Other;
  localparam int Neither = !Mode;
  localparam int Shifted = (Mode << 3) | (Other & 3);
  localparam int Logical = -Mode >> 28;
  localparam logic [3:0] Pick = 4'b0110;

  if (Registered) begin : g_out
    logic [Width-1:0] state_q;
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) state_q <= ResetValue;
      else state_q <= data_i;
    end
    assign data_o = state_q;
  end else begin : g_out_comb
    logic state_q;
    assign state_q = ^data_i;
    assign data_o = state_q ? data_i ^ ResetValue : ~data_i;
  end

  for (genvar i = 0; i < 4; i++) begin : g_math
    if (Pick[i] == 1'b1) begin : g_set
      logic [7:0] byte_d;
      assign byte_d = 8'(Both + 2 * Neither + i);
      assign math_o[8*i+:8] = byte_d;
    end else begin : g_clear
      logic [3:0] byte_d;
      assign byte_d = 4'(Shifted + Logical + i);
      assign math_o[8*i+:8] = {4'h0, byte_d};
    end
  end

  assign half_o = data_i[sel_i[0]+:Half] ^ Flip;

  // A write to a part that moves, its width a parameter.
  always_ff @(posedge clk_i or negedge rst_ni) begin
    if (!rst_ni) slot_o <= '0;
    else slot_o[sel_i[0]*Half+:Half] <= data_i[Half-1:0];
  end

  if (Width > 4 && ResetValue[0]) begin : g_low
    assign low_o = ~data_i[0];
  end else begin : g_high
    assign low_o = ~data_i[Width-1];
  end
endmodule

module parameters (
    input  logic       clk_i,
    input  logic       rst_ni,
    input  logic [7:0] data_i,
    input  logic [1:0] sel_i,
    output logic [7:0] wide_o,
    output logic [3:0] narrow_o,
    output logic [31:0] math_o,
    output logic [31:0] plain_o,
    output logic [3:0]  half_o,
    output logic [1:0]  small_o,
    output logic        low_o,
    output logic        top_o,
    output logic [7:0]  slot_o,
    output logic [3:0]  spot_o
);
  tile #(
      .Width(8),
      .ResetValue(8'ha5),
      .Flip(4'h9),
      .Registered(1),
      .Mode(5)
  ) u_wide (
      .clk_i,
      .rst_ni,
      .data_i,
      .sel_i,
      .data_o(wide_o),
      .math_o,
      .half_o,
      .low_o,
      .slot_o
  );

  tile u_narrow (
      .clk_i,
      .rst_ni,
      .data_i(data_i[3:0]),
      .sel_i,
      .data_o(narrow_o),
      .math_o(plain_o),
      .half_o(small_o),
      .low_o(top_o),
      .slot_o(spot_o)
  );
endmodule
