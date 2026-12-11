package bus_pkg is
  type bus_req_t is record
    addr : std_ulogic_vector(3 downto 0);
    stb  : std_ulogic;
  end record;
  constant req_terminate_c : bus_req_t := (
    addr => (others => '0'),
    stb  => '0'
  );
end package bus_pkg;

entity e is
  port (clk : in std_logic);
end e;
use work.bus_pkg.all;
architecture rtl of e is
  signal req : bus_req_t;
begin
  req <= req_terminate_c;
end rtl;
