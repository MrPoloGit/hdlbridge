entity e is
  generic (N : natural := 4);
  port (a : in bit_vector(N-1 downto 0); y : out bit_vector(N-1 downto 0));
end e;
architecture rtl of e is
begin
  g: for i in 0 to N-1 generate
    y(i) <= not a(i);
  end generate;
end rtl;
