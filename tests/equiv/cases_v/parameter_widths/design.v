// Parameter-sized signals cut and extended to fixed widths, in instances narrower and wider than
// the defaults, and a parameter-wide constant cut to a fixed width.
module sized #(parameter W = 5, parameter L = 20) (
    input [W-1:0] a,
    input [W+1:0] b,
    input signed [L-1:0] t,
    input [3:0] n,
    input c,
    output y,
    output [3:0] z,
    output reg [3:0] part,
    output [15:0] x
);
    assign y = c ^ (a & b);
    assign z = a;
    assign x = (t >>> n) ^ (4'h2 * 1'sh0);

    always @* begin
        part = 4'd0;
        part[1:0] = a;
    end
endmodule

module parameter_widths (
    input [8:0] a,
    input [10:0] b,
    input [23:0] t,
    input [3:0] n,
    input c,
    output [2:0] y,
    output [11:0] z,
    output [11:0] part,
    output [47:0] x
);
    sized u0 (.a(a[4:0]), .b(b[6:0]), .t(t[19:0]), .n(n), .c(c),
              .y(y[0]), .z(z[3:0]), .part(part[3:0]), .x(x[15:0]));
    sized #(.W(3), .L(24)) u1 (.a(a[2:0]), .b(b[4:0]), .t(t), .n(n), .c(c),
                               .y(y[1]), .z(z[7:4]), .part(part[7:4]), .x(x[31:16]));
    sized #(.W(9), .L(18)) u2 (.a(a), .b(b), .t(t[17:0]), .n(n), .c(c),
                               .y(y[2]), .z(z[11:8]), .part(part[11:8]), .x(x[47:32]));
endmodule
