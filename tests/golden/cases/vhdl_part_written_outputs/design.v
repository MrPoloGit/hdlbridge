// Outputs with a starting value: written by part, they are driven from a signal of their own.
module m (
    input clk,
    input [1:0] d,
    output reg [3:0] by_part = 4'd9,
    output reg [3:0] by_task = 4'd6,
    output reg [3:0] whole = 4'd5
);
    task put(output target, input value);
        target = value;
    endtask

    always @(posedge clk) begin
        by_part[0] <= d[0];
        put(by_task[1], d[1]);
        whole <= {d, d};
    end
endmodule
