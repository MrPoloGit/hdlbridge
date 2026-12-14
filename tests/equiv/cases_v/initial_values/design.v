// Starting values: from declarations, 'initial' blocks and $readmemh.
module initial_values (
    input clk,
    input [2:0] address,
    input step,
    output reg [7:0] rom_data,
    output reg [3:0] counter,
    output reg [7:0] pattern,
    output reg flag
);
    reg [7:0] rom [0:7];
    reg [7:0] table_ [7:0];
    reg [3:0] start = 4'd9;
    integer i;

    initial begin
        $readmemh("words.hex", rom);
        for (i = 0; i < 8; i = i + 1)
            table_[i] = 8'h10 * i + 3;
        counter = 4'd5;
        flag = 1'b1;
    end

    always @(posedge clk) begin
        rom_data <= rom[address];
        pattern <= table_[address] ^ {start, start};
        if (step) begin
            counter <= counter + 1;
            flag <= ~flag;
        end
    end
endmodule
