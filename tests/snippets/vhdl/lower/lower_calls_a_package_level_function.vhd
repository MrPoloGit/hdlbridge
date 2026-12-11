package util_pkg is
  function is_zero_f(d : std_logic_vector(3 downto 0)) return std_logic;
end package util_pkg;

package body util_pkg is
  function is_zero_f(d : std_logic_vector(3 downto 0)) return std_logic is
  begin
    if d = "0000" then
      return '1';
    else
      return '0';
    end if;
  end function is_zero_f;
end package body util_pkg;

entity e is
  port (a : in std_logic_vector(3 downto 0);
        y : out std_logic);
end e;
use work.util_pkg.all;
architecture rtl of e is
begin
  y <= is_zero_f(a);
end rtl;
