// Blocking assignments: variables where a value is read back, signals where it isn't.
module blocking (
    input clk,
    input [7:0] a,
    input [7:0] b,
    input invert,
    output reg [7:0] result,
    output reg [7:0] plain,
    output reg [3:0] ones,
    output reg [7:0] pipelined,
    output reg [7:0] pieces,
    output reg latched
);
    reg [7:0] temp;
    reg [7:0] stage;
    integer i;

    always @* begin
        temp = a & b;
        if (invert)
            temp = ~temp;
        result = temp + 1;
    end

    always @(a or b)
        plain = a | b;

    always @* begin
        ones = 4'd0;
        if (a[0]) ones = ones + 1;
        if (a[1]) ones = ones + 1;
        if (a[2]) ones = ones + 1;
    end

    always @(posedge clk) begin
        stage = a + b;
        pipelined <= stage ^ 8'h55;
    end

    always @* begin
        pieces[3:0] = a[3:0];
        pieces[7:4] = b[7:4];
        pieces[0] = invert;
    end

    always @*
        if (invert) latched = a[0];
endmodule
