entity e is
  generic (DEPTH : integer := 100;
           ADDR_WIDTH : integer := integer(ceil(log2(real(DEPTH)))));
  port (addr : in std_logic_vector(ADDR_WIDTH - 1 downto 0));
end e;
architecture rtl of e is
begin
end rtl;
