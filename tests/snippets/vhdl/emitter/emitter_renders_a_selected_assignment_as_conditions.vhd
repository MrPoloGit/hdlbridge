entity e is
  port (s : in bit_vector(1 downto 0); y : out bit);
end e;
architecture rtl of e is
begin
  with s select y <= '1' when "00" | "01", '0' when others;
end rtl;
