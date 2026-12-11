entity e is end e;
architecture rtl of e is
  type ram_t is array (0 to 3) of std_logic_vector(7 downto 0);
  signal mem : ram_t := ("00000001", "00000010");
begin
end rtl;
