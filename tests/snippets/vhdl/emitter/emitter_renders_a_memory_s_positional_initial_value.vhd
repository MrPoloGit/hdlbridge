entity e is end e;
architecture rtl of e is
  type ram_t is array (0 to 2) of std_logic_vector(3 downto 0);
  signal mem : ram_t := ("0001", "0010", "0100");
begin
end rtl;
