entity e is
  port (addr : in std_logic_vector(3 downto 0);
        din : in std_logic_vector(7 downto 0);
        dout : out std_logic_vector(7 downto 0));
end e;
architecture rtl of e is
  type ram_t is array (0 to 15) of std_logic_vector(7 downto 0);
  signal mem : ram_t;
begin
  mem(to_integer(unsigned(addr))) <= din;
  dout <= mem(to_integer(unsigned(addr)));
end rtl;
