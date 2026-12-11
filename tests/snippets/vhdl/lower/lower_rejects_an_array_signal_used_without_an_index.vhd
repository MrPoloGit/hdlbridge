entity e is end e;
architecture rtl of e is
  type ram_t is array (0 to 15) of std_logic_vector(7 downto 0);
  signal mem, mem2 : ram_t;
begin
  mem <= mem2;
end rtl;
