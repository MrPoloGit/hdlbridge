entity func_demo is
    port (
        a : in  std_logic_vector(3 downto 0);
        b : in  std_logic_vector(3 downto 0);
        q : out std_logic_vector(3 downto 0)
    );
end entity func_demo;

architecture rtl of func_demo is
    function my_max(x, y : std_logic_vector(3 downto 0)) return std_logic_vector(3 downto 0) is
        variable r : std_logic_vector(3 downto 0);
    begin
        if x > y then
            r := x;
        else
            r := y;
        end if;
        return r;
    end function my_max;
begin
    q <= my_max(a, b);
end architecture rtl;
