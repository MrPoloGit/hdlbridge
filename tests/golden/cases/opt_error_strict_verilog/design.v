module has_memory(input wire clk, input wire [1:0] a, input wire [3:0] d, output reg [3:0] q);
  reg [3:0] mem [0:3];
  always @(posedge clk) begin
    mem[a] <= d;
    q <= mem[a];
  end
endmodule

module has_unsized(input wire [3:0] d, output wire y);
  assign y = d == 7;
endmodule
