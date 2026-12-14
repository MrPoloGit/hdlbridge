// Loops that step by more than one or by a parameter, and 'repeat', at two widths.
module stepped #(parameter W = 8, parameter STEP = 2) (
    input [W-1:0] a, b,
    output reg [W-1:0] even, odd_down, pairs,
    output reg [3:0] ones, twice,
    output [W-1:0] swapped
);
    integer i, j, k;
    always @* begin
        even = a;
        for (i = 0; i < W; i = i + 2)
            even[i] = b[i];
        odd_down = a;
        for (j = W - 1; j >= 1; j = j - 2)
            odd_down[j] = b[j];
        pairs = b;
        for (k = 0; k < W; k = k + STEP)
            pairs[k +: STEP] = a[k +: STEP];
    end

    integer n;
    always @* begin
        twice = 1;
        repeat (3)
            twice = twice + twice + {3'b0, a[0]};
        ones = 0;
        for (n = W - 1; n >= 0; n = n - 1)
            ones = ones + {3'b0, a[n]};
    end

    genvar g;
    generate
        for (g = 0; g < W; g = g + 2) begin : halves
            assign swapped[g] = a[g + 1];
            assign swapped[g + 1] = a[g];
        end
    endgenerate
endmodule

module loops_stepped (
    input [7:0] a, b,
    output [7:0] even, odd_down, pairs, swapped,
    output [3:0] ones, twice,
    output [11:0] even_w, odd_w, pairs_w, swapped_w,
    output [3:0] ones_w, twice_w
);
    stepped u (.a(a), .b(b), .even(even), .odd_down(odd_down), .pairs(pairs), .ones(ones),
               .twice(twice), .swapped(swapped));
    stepped #(.W(12), .STEP(3)) v (.a({a[3:0], ~a}), .b({b[3:0], ~b}), .even(even_w),
                                   .odd_down(odd_w), .pairs(pairs_w), .ones(ones_w),
                                   .twice(twice_w), .swapped(swapped_w));
endmodule
