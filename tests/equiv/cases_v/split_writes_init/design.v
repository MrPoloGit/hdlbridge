// Registers with starting values, written by the bit and by the slice, on ports whose signedness
// differs from the signal connected to them. A higher part is never written, a lower one is.
module parts (
    input clk,
    input sel,
    input [1:0] d,
    output reg signed [3:0] bits = 4'b1000,
    output reg signed [3:0] mixed = 4'b1010,
    output reg signed [5:0] slices = 6'b110101
);
    always @(posedge clk) begin
        if (sel & ~sel) bits[1] <= d[1];
        else bits[0] <= d[0];
        if (sel & d[0]) mixed <= 4'b0110;
        else mixed[0] <= d[1];
        if (sel & ~sel) slices[3:2] <= d;
        else slices[1:0] <= d;
    end
endmodule

module split_writes_init (
    input clk,
    input sel,
    input [1:0] d,
    output [3:0] bits,
    output [3:0] mixed,
    output [5:0] slices
);
    parts u (.clk(clk), .sel(sel), .d(d), .bits(bits), .mixed(mixed), .slices(slices));
endmodule
