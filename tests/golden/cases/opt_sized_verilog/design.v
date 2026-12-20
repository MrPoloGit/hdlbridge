// Numbers without a size where no value is made: ranges, parameters, indices and shift amounts.
module m #(parameter W = 4) (input wire clk, input wire [1:0] a, input wire [W-1:0] d,
                             output reg [W-1:0] q, output wire [W-1:0] y);
  localparam LAST = 3;
  reg [W-1:0] mem [0:LAST];
  assign y = d << 2;
  always @(posedge clk) begin
    mem[a] <= d;
    q <= mem[0];
  end
endmodule
