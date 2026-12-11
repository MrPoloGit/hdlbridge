entity e is end e;
architecture rtl of e is
begin
  b1 : block is
    signal s : std_logic;
  begin
    s <= '1';
    y <= s;
  end block b1;
end rtl;
