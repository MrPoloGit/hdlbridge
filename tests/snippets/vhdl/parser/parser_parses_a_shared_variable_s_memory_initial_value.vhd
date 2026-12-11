entity e is end e;
architecture rtl of e is
  type ram_t is array (0 to 3) of std_logic_vector(7 downto 0);
  shared variable ram : ram_t := (others => "00000000");
begin
end rtl;
