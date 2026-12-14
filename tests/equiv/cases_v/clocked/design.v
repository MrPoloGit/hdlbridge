// Clocked processes: resets of both kinds, a state machine, concatenated targets.
module clocked (
    input clk,
    input rst,
    input arst_n,
    input enable,
    input [7:0] data,
    output reg [7:0] count,
    output reg [7:0] held,
    output reg carry,
    output reg [1:0] state,
    output busy,
    output reg [3:0] high, low,
    output reg toggled
);
    localparam IDLE = 2'd0, RUN = 2'd1, DONE = 2'd2;

    // Synchronous reset.
    always @(posedge clk) begin
        if (rst)
            count <= 0;
        else if (enable)
            count <= count + 1;
    end

    // Asynchronous reset.
    always @(posedge clk or negedge arst_n)
        if (!arst_n) begin
            held <= 8'h00;
            carry <= 1'b0;
        end else begin
            {carry, held} <= held + data;
        end

    always @(posedge clk) begin
        if (rst) begin
            state <= IDLE;
        end else begin
            case (state)
                IDLE: if (enable) state <= RUN;
                RUN: if (count == 8'd10) state <= DONE;
                DONE: state <= IDLE;
                default: state <= IDLE;
            endcase
        end
    end

    assign busy = state != IDLE;

    always @(negedge clk)
        {high, low} <= data;

    always @(posedge clk)
        if (rst) toggled <= 0;
        else toggled <= ~toggled;
endmodule
