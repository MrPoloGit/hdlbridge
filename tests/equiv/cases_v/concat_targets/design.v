// '{a, b} = ..' with parameter-sized parts, constant concatenations and strings.
module joined #(parameter W = 4) (
    input clk,
    input [W-1:0] a, b,
    output [W-1:0] sum, high,
    output carry,
    output reg [W-1:0] swapped_high, swapped_low,
    output reg [W:0] registered
);
    assign {carry, sum} = a + b;
    wire [W-1:0] unused;
    assign {high, unused} = {a & b, a | b};

    always @*
        {swapped_high, swapped_low} = {~b, ~a};

    always @(posedge clk)
        {registered[W], registered[W-1:0]} <= a - b;
endmodule

module concat_targets (
    input clk,
    input [3:0] a, b,
    input [8:0] c, d,
    output [3:0] sum, high, swapped_high, swapped_low,
    output [8:0] sum_w, high_w, swapped_high_w, swapped_low_w,
    output carry, carry_w,
    output [4:0] registered,
    output [9:0] registered_w,
    output [35:0] constant,
    output [23:0] text
);
    localparam [35:0] TAG = {4'b0010, 32'h89ABCDEF};
    assign constant = TAG ^ {b, 28'b0, a};
    assign text = "h\no";

    joined u (.clk(clk), .a(a), .b(b), .sum(sum), .high(high), .carry(carry),
              .swapped_high(swapped_high), .swapped_low(swapped_low), .registered(registered));
    joined #(.W(9)) v (.clk(clk), .a(c), .b(d), .sum(sum_w), .high(high_w), .carry(carry_w),
                       .swapped_high(swapped_high_w), .swapped_low(swapped_low_w),
                       .registered(registered_w));
endmodule
