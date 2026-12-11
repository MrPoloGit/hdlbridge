entity e is
  port (x : in std_logic; y : out std_logic);
end e;
architecture rtl of e is
begin
  b1 : block is
    signal s : std_logic;
  begin
    s <= x;
    y <= s;
  end block b1;
end rtl;
