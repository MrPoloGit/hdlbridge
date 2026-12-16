// A parameter sized by another and set wider than its default, names reused by sibling generate
// blocks, and a branch on a genvar whose select is empty in the iteration that skips it.
module bank #(
    parameter int unsigned W = 8,
    parameter logic [W-1:0] Init = '0
) (
    input  logic         clk_i,
    input  logic         rst_ni,
    input  logic [W-1:0] d_i,
    output logic [W-1:0] q_o,
    output logic [W-1:0] below_o,
    output logic [W-1:0] other_o,
    output logic [3:0]   tag_o
);
  for (genvar b = 0; b < W; b++) begin : g_bits
    if (b == 0) begin : g_first
      assign below_o[b] = 1'b0;
    end else begin : g_rest
      assign below_o[b] = &d_i[b-1:0];
    end
  end

  for (genvar i = 0; i < 2; i++) begin : g_low
    logic hold_q;
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) hold_q <= Init[i];
      else hold_q <= d_i[i];
    end
    assign q_o[i] = hold_q;
  end

  for (genvar i = 2; i < W; i++) begin : g_high
    logic hold_q;
    always_ff @(posedge clk_i or negedge rst_ni) begin
      if (!rst_ni) hold_q <= Init[i];
      else hold_q <= ~d_i[i];
    end
    assign q_o[i] = hold_q;
  end

  // Bits of a genvar inside a concatenation, which Verilog can't take from the genvar itself.
  for (genvar i = 0; i < 4; i++) begin : g_tag
    logic [3:0] pair;
    assign pair = {i[1:0], d_i[1:0]};
    assign tag_o[i] = ^pair ^ (d_i[3:0] == 4'(i));
  end

  assign other_o = Init;
endmodule

module generates (
    input  logic        clk_i,
    input  logic        rst_ni,
    input  logic [15:0] d_i,
    output logic [15:0] q_o,
    output logic [15:0] below_o,
    output logic [15:0] init_o,
    output logic [3:0]  tag_o
);
  bank #(
      .W(16),
      .Init(16'hbeef)
  ) u_bank (
      .clk_i,
      .rst_ni,
      .d_i,
      .q_o,
      .below_o,
      .other_o(init_o),
      .tag_o
  );
endmodule
