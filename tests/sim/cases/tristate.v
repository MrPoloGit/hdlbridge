// An inout port driven through a tri-state.
// sim: release pad while drive
module tristate (
    input drive,
    input [3:0] value,
    inout [3:0] pad,
    output [3:0] seen
);
    assign pad = drive ? value : 4'bz;
    assign seen = pad;
endmodule
