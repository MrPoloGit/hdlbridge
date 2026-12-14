// Memories filled from files: $readmemb and $readmemh, addresses and a range of words.
module rom_files (
    input clk,
    input [3:0] addr,
    input [2:0] sel,
    output [7:0] bits,
    output reg [7:0] hex,
    output [3:0] part
);
    reg [7:0] bin_rom [0:15];
    reg [7:0] hex_rom [0:15];
    reg [3:0] part_rom [0:7];

    initial begin
        $readmemb("words.bin", bin_rom);
        $readmemh("words.hex", hex_rom);
        $readmemb("part.bin", part_rom, 2, 5);
    end

    assign bits = bin_rom[addr];
    assign part = part_rom[sel];

    always @(posedge clk)
        hex <= hex_rom[addr];
endmodule
