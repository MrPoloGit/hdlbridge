entity fsm is
    port (
        clk : in std_logic;
        go  : in std_logic;
        state_out : out std_logic_vector(1 downto 0)
    );
end entity fsm;

architecture rtl of fsm is
    signal state : std_logic_vector(1 downto 0);
begin
    process is
        variable next_state : std_logic_vector(1 downto 0);
    begin
        wait until rising_edge(clk);
        case state is
            when "00" =>
                if go = '1' then
                    next_state := "01";
                else
                    next_state := "00";
                end if;
            when "01" | "10" =>
                next_state := "10";
            when others =>
                next_state := "00";
        end case;
        state <= next_state;
    end process;

    state_out <= state;
end architecture rtl;
