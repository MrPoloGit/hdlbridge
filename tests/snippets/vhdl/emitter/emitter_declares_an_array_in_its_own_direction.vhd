entity e is
  port (a : in bit; y : out bit);
end e;
architecture rtl of e is
  type t is array (3 downto 0) of bit;
  signal s : t := ('1', '0', '0', '0');
begin
  y <= s(3) and a;
end rtl;
