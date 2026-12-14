// Parameter-sized logic elaborated at a width larger and smaller than the default.
module sized #(parameter WIDTH = 4, parameter signed [15:0] BIAS = -16'sd3) (
    input clk,
    input rst,
    input [WIDTH-1:0] a,
    input signed [WIDTH-1:0] s,
    output reg [WIDTH-1:0] count,
    output [WIDTH-1:0] offset,
    output [WIDTH-1:0] ones,
    output above, is_ten,
    output signed [WIDTH-1:0] biased,
    output top_bit,
    output [15:0] padded
);
    // A width that shrinks as the parameter grows.
    wire [15-WIDTH:0] pad;
    assign pad = {16-WIDTH{1'b1}};
    assign padded = {pad, a};
    always @(posedge clk)
        if (rst) count <= 'd200;
        else count <= count + 1;
    assign offset = a + 8'hC8;
    assign ones = {WIDTH{1'b1}} ^ a;
    assign above = a > 8'd200;
    assign is_ten = a == 10;
    assign biased = s - 4'sd2;
    assign top_bit = a[WIDTH-1];
endmodule

module overrides (
    input clk,
    input rst,
    input [11:0] wide,
    input [0:0] single,
    output [11:0] count_w, offset_w, ones_w, biased_w,
    output above_w, is_ten_w, top_w,
    output [15:0] padded_w, padded_1,
    output [0:0] count_1, offset_1, ones_1, biased_1,
    output above_1, is_ten_1, top_1
);
    sized #(.WIDTH(12)) u_wide (clk, rst, wide, wide, count_w, offset_w, ones_w, above_w,
                                is_ten_w, biased_w, top_w, padded_w);
    sized #(.WIDTH(1)) u_single (clk, rst, single, single, count_1, offset_1, ones_1, above_1,
                                 is_ten_1, biased_1, top_1, padded_1);
endmodule
