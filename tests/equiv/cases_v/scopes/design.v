// Variables declared in named blocks, constants declared in generate blocks, cut constants.
module scopes #(parameter W = 4, parameter SEL = 1) (
    input              clk,
    input      [W-1:0] a,
    input      [W-1:0] b,
    output     [W-1:0] mirrored,
    output     [W*2-1:0] joined,
    output reg [3:0]   ones,
    output reg [3:0]   zeros,
    output reg [W-1:0] held,
    output     [4:0]   cut
);
  localparam [3:0] K = 20; // 4, as four bits hold it
  wire [K:0] narrow = {a, 1'b1};
  assign cut = ~narrow;

  always @* begin : count_ones
    integer i;
    reg [3:0] total;
    total = 0;
    for (i = 0; i < W; i = i + 1)
      total = total + a[i];
    ones = total;
  end

  always @* begin : count_zeros
    integer i;
    reg [3:0] total;
    total = W;
    for (i = 0; i < W; i = i + 1)
      total = total - b[i];
    zeros = total;
  end

  always @(posedge clk) begin : step
    reg [W-1:0] mixed;
    mixed = a ^ b;
    begin : inner
      reg [W-1:0] mixed;
      mixed = a & b;
      held <= mixed;
    end
    if (mixed == 0)
      held <= a;
  end

  genvar g;
  generate
    if (SEL) begin : pick
      localparam H = W * 2;
      localparam [3:0] MASK = 4'hA;
      wire [H-1:0] both;
      assign both = {a, b ^ MASK};
      assign joined = both;
    end else begin : other
      localparam H = W + W;
      assign joined = {H{1'b0}};
    end
    for (g = 0; g < W; g = g + 1) begin : bitwise
      localparam FROM = W - 1 - g;
      assign mirrored[g] = a[FROM];
    end
  endgenerate
endmodule
