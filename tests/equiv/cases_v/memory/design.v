// A register file with a clocked write and both kinds of read.
module memory (
    input clk,
    input we,
    input [2:0] waddr,
    input [2:0] raddr,
    input [7:0] din,
    output [7:0] dout,
    output reg [7:0] registered
);
    reg [7:0] store [0:7];

    always @(posedge clk) begin
        if (we)
            store[waddr] <= din;
        // The write address, so the read sees what was there before this edge. (Reading
        // raddr would give both sides' netlists an alias of dout to cut at differently.)
        registered <= store[waddr];
    end

    // A bit of a word isn't read here: GHDL's synthesis then builds the RAM twice, and EQY
    // can't match two copies to one (the VHDL emitter unit test covers that form).
    assign dout = store[raddr];
endmodule
