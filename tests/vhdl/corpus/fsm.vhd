entity fsm is
    port (
        clk   : in  std_logic;
        rst   : in  std_logic;
        start : in  std_logic;
        busy  : out std_logic
    );
end fsm;

architecture rtl of fsm is
    signal running : std_logic;
begin
    process (clk) is
    begin
        if rst = '1' then
            running <= '0';
        elsif rising_edge(clk) then
            if running = '0' then
                if start = '1' then
                    running <= '1';
                end if;
            else
                running <= '0';
            end if;
        end if;
    end process;

    busy <= running;
end rtl;
