// Functions become VHDL functions; tasks become procedures.
// A simulation doesn't see 'mask' changing through apply_mask, which synthesis does.
// sim: ignore masked
module routines (
    input clk,
    input [7:0] a,
    input [7:0] b,
    input [7:0] mask,
    output [7:0] biggest,
    output [3:0] ones,
    output [8:0] total,
    output [7:0] masked,
    output reg [7:0] low, high,
    output reg [7:0] doubled
);
    function [7:0] maximum(input [7:0] x, input [7:0] y);
        maximum = x > y ? x : y;
    endfunction

    function [3:0] count_ones;
        input [7:0] value;
        integer k;
        begin
            count_ones = 0;
            for (k = 0; k < 8; k = k + 1)
                count_ones = count_ones + value[k];
        end
    endfunction

    // Reads a signal that isn't an argument.
    function [7:0] apply_mask(input [7:0] x);
        apply_mask = x & mask;
    endfunction

    function [8:0] add(input [7:0] x, input [7:0] y);
        add = x + y;
    endfunction

    task sort;
        input [7:0] x, y;
        output [7:0] smaller, larger;
        begin
            if (x < y) begin
                smaller = x;
                larger = y;
            end else begin
                smaller = y;
                larger = x;
            end
        end
    endtask

    task nothing;
    begin
    end
    endtask

    assign biggest = maximum(a, maximum(b, mask));
    assign ones = count_ones(a);
    assign total = add(a, b);
    assign masked = apply_mask(a ^ b);

    always @*
        sort(a, b, low, high);

    always @(posedge clk) begin
        nothing;
        doubled <= maximum(a, b) << 1;
    end
endmodule
