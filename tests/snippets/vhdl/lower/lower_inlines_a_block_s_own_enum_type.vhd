entity e is end e;
architecture rtl of e is
begin
  b1 : block is
    type state_t is (IDLE, RUN);
    signal state : state_t;
  begin
  end block b1;
end rtl;
