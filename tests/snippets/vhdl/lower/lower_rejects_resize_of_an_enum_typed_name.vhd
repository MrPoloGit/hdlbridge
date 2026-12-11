entity e is
  port (y : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
  type state_t is (IDLE, RUN);
  signal state : state_t;
begin
  y <= std_logic_vector(resize(unsigned(state), 4));
end rtl;
