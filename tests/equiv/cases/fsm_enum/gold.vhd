library ieee;
use ieee.std_logic_1164.all;

entity fsm_enum is
    port (
        clk  : in  std_logic;
        rst  : in  std_logic;
        go   : in  std_logic;
        busy : out std_logic
    );
end entity fsm_enum;

architecture rtl of fsm_enum is
    type state_t is (IDLE, RUN, DONE);
    signal state : state_t;
begin
    process (state)
    begin
        if state = RUN then
            busy <= '1';
        else
            busy <= '0';
        end if;
    end process;

    process (clk)
    begin
        if rising_edge(clk) then
            if rst = '1' then
                state <= IDLE;
            else
                case state is
                    when IDLE =>
                        if go = '1' then
                            state <= RUN;
                        end if;
                    when RUN =>
                        state <= DONE;
                    when DONE =>
                        state <= IDLE;
                end case;
            end if;
        end if;
    end process;
end architecture rtl;
