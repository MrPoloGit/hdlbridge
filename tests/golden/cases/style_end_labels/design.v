module m #(parameter N = 2) (input wire [7:0] a, output wire [7:0] y);
    function [7:0] flipped(input [7:0] x);
        flipped = ~x;
    endfunction
    genvar i;
    generate for (i = 0; i < N; i = i + 1) begin : bits
        assign y[i] = a[i];
    end endgenerate
    assign y[7:2] = flipped(a) >> 2;
endmodule
