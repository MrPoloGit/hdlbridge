module pair(input wire a, input wire b, output wire y);
    assign y = a & b;
endmodule

module m(
    input wire clk,
    input wire en,
    input wire [3:0] d,   // the data
    input wire [3:0] mask,
    output wire y, output wire z
);
    pair u (.a(clk), .b(en), .y(y));
    assign z = ^(d & mask);
endmodule
