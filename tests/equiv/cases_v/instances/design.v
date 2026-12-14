// Parameterized instances: named and ordered connections, expressions on ports.
module adder #(parameter W = 4) (input [W-1:0] a, input [W-1:0] b, output [W-1:0] y);
    assign y = a + b;
endmodule

module delay (input clk, input [7:0] d, output reg [7:0] q);
    always @(posedge clk) q <= d;
endmodule

module instances (
    input clk,
    input [7:0] x,
    input [7:0] y,
    input [3:0] z,
    output [7:0] total,
    output [3:0] narrow,
    output [7:0] later,
    output [8:0] widened
);
    wire [7:0] partial;

    adder #(.W(8)) u_add (.a(x), .b(y), .y(partial));
    adder u_small (z, x[3:0], narrow);
    adder #(8) u_more (.a(partial), .b(x & y), .y(total));
    delay u_delay (.clk(clk), .d(total), .q(later));
    delay u_wide (.clk(clk), .d(z), .q(widened));
endmodule
