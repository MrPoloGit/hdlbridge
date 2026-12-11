entity e is
  port (y : out std_logic_vector(3 downto 0));
end e;
architecture rtl of e is
begin
  y <= "01HL";
end rtl;
