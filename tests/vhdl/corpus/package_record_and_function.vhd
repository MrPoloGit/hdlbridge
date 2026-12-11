package util_pkg is
    type req_t is record
        addr : std_ulogic_vector(7 downto 0);
        stb  : std_ulogic;
    end record;
    constant req_terminate_c : req_t := (
        addr => (others => '0'),
        stb  => '0'
    );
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

entity package_record_and_function is
    port (
        a : in std_logic_vector(3 downto 0);
        y : out std_logic
    );
end entity package_record_and_function;

use work.util_pkg.all;
architecture rtl of package_record_and_function is
    signal req : req_t;
begin
    req <= req_terminate_c;
    y <= is_zero_f(a);
end architecture rtl;
