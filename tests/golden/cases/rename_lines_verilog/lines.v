`include "decls.vh"

module first(input wire a, output wire y);
    wire signal;
    assign signal = a;
    assign y = signal;
endmodule

module second(input wire a, output wire y, output wire z);
    `DECLS
    wire entity = a;
    wire A_1, a_1;
    assign A_1 = a;
    assign a_1 = a;
    assign process = A_1 & a_1;
    assign y = process;
    assign z = entity;
endmodule
