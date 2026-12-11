entity e is
  port (a : in std_logic);
end e;
architecture rtl of e is
begin
  blk1 : block is
  begin
    assert a = '1';
  end block blk1;
end rtl;
