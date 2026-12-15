// Tri-state inout ports: vectors, a single bit, parameter widths, a registered read, and an
// inout passed down to an instance.
module pad_cell #(parameter W = 4) (
    input oe,
    input [W-1:0] to_pad,
    inout [W-1:0] pad,
    output [W-1:0] from_pad
);
    assign pad = oe ? to_pad : {W{1'bz}};
    assign from_pad = pad;
endmodule

// sim: release pad while drive
// sim: release data while drive
// sim: release sda while !ack_n
module inout_ports #(parameter W = 4) (
    input clk,
    input drive,
    input ack_n,
    input [W-1:0] value,
    inout [W-1:0] pad,
    inout sda,
    inout [7:0] data,
    output [W-1:0] seen,
    output reg [7:0] held,
    output low
);
    pad_cell #(.W(W)) u_pad (.oe(drive), .to_pad(value), .pad(pad), .from_pad(seen));
    assign sda = ack_n ? 1'bz : 1'b0;
    assign low = !sda;
    assign data = (drive && !ack_n) ? held + 8'd1 : 8'hzz;
    always @(posedge clk)
        if (!drive)
            held <= data;
endmodule
