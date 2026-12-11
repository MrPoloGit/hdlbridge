entity e is end e;
architecture rtl of e is
  type ram_t is array (0 to 1) of std_logic_vector(7 downto 0);
  signal other : std_logic_vector(7 downto 0);
  signal mem : ram_t := (other, "00000001");
begin
end rtl;
