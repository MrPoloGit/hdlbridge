// Words SystemVerilog reserves, declared as names. An escaped one is a name.
module m(input logic a, input logic [3:0] d, output logic y, output logic [3:0] q);
    logic tagged;
    logic \logic ;

    assign \logic  = a;
    assign tagged = \logic ;
    assign y = tagged;

    for (genvar soft = 0; soft < 2; soft++) begin : g
        assign q[soft] = d[soft];
    end

    always_comb begin
        for (int matches = 2; matches < 4; matches++) q[matches] = d[matches];
    end
endmodule
