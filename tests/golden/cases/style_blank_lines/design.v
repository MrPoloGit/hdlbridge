module m (

    input wire clk,
    input wire d,

    // two outputs
    output reg q,
    output reg r
);
    wire n;


    assign n = ~d;
    wire k = d;

    always @(posedge clk) begin
        q <= n;

        r <= k;
    end
endmodule
