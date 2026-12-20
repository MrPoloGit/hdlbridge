// The VHDL adds no lint warning of its own: a signal a function reads goes by another name
// inside it, a genvar is cut without truncating, and a switched-off loop's counter is no signal.
module m #(parameter CLEAR = 0) (
    input  wire [3:0] a,
    input  wire [3:0] mask,
    output wire [3:0] y,
    output wire [7:0] lanes
);
    integer n;
    reg [3:0] store [0:3];

    initial begin
        if (CLEAR) begin
            for (n = 0; n < 4; n = n + 1)
                store[n] = 4'd0;
        end
    end

    function [3:0] masked(input [3:0] x);
        masked = x & mask;
    endfunction

    assign y = masked(a);

    genvar i;
    generate
        for (i = 0; i < 4; i = i + 1) begin : lane
            assign lanes[2*i+1:2*i] = i[1:0];
        end
    endgenerate
endmodule
