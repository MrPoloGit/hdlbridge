// 'while' with a count only simulation can follow, and 'repeat', which Yosys can't both read.
module waits (
    input [7:0] value,
    output reg [3:0] ones,
    output reg [3:0] leading,
    output reg [7:0] shifted
);
    reg [7:0] left;
    integer i;

    always @* begin
        ones = 0;
        left = value;
        while (left != 0) begin
            ones = ones + {3'b0, left[0]};
            left = left >> 1;
        end
        i = 7;
        leading = 0;
        while (i >= 0 && !value[i]) begin
            leading = leading + 1;
            i = i - 1;
        end
        shifted = value;
        repeat (3)
            shifted = {shifted[6:0], shifted[7]};
    end
endmodule
