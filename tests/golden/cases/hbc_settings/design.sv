// The control file silences the first module's warning, not the second's.
module quiet(input logic a, output logic y);
    logic signal;
    assign signal = a;
    assign y = signal;
endmodule

module loud(input logic a, output logic y);
    logic process;
    assign process = a;
    assign y = process;
endmodule
