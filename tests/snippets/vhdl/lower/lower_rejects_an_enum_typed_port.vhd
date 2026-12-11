entity e is
  port (state : in state_t);
end e;
architecture rtl of e is
  type state_t is (IDLE, RUN);
begin
end rtl;
