entity e is
  port (sel : in std_logic; y : out std_logic);
end e;
architecture rtl of e is
begin
  gen1 : if sel = '1' generate
    y <= '1';
  end generate gen1;
end rtl;
