entity e is
  port (clk : in std_logic);
end e;
architecture rtl of e is
  type state_t is (IDLE, RUN);
  signal state : state_t;
begin
  process (clk)
  begin
    if rising_edge(clk) then
      case state is
        when IDLE => state <= RUN;
        when RUN => state <= IDLE;
      end case;
    end if;
  end process;
end rtl;
