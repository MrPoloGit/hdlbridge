entity e is end e;
architecture rtl of e is
  type state_t is (IDLE, RUN);
  type history_t is array (0 to 3) of state_t;
  signal history : history_t;
begin
end rtl;
