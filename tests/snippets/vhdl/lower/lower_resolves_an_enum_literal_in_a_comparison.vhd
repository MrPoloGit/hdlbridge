entity e is
  port (busy : out std_logic);
end e;
architecture rtl of e is
  type state_t is (IDLE, RUN);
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
end rtl;
