entity e is
  generic (WIDTH : integer := 8);
  port (cnt : in std_logic_vector(7 downto 0); hit : out std_logic);
end e;
architecture rtl of e is
begin
  hit <= '1' when unsigned(cnt) = WIDTH else '0';
end rtl;
