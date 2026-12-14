entity e is
  generic (N : natural);
  port (d : in bit; y : out bit);
end e;

architecture rtl of e is
begin
  g : for i in 1 to N generate
    y <= d;
  end generate;
end rtl;
