entity e is end e;
architecture rtl of e is
  type ram_t is array (0 to 3) of std_logic_vector(7 downto 0);
  type bus_t is record
    mem : ram_t;
  end record;
begin
end rtl;
